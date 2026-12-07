{
  description = "Verified Proxy UI plugin for the Logos application";

  inputs = {
    logos-module-builder.url = "github:logos-co/logos-module-builder";
    nix-bundle-lgx.url = "github:logos-co/nix-bundle-lgx";
    # Without the follows it drags its own module-builder, and a skewed generated
    # ABI segfaults the module inside provider init.
    verified_proxy_module = {
      url = "github:logos-co/logos-verified-proxy-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
    # Where "Fetch finalized" asks in beacon-module mode.
    beacon_api_module = {
      url = "github:logos-co/logos-evm-beacon-api-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
    # contracts/intents.lidl, for the backend's bind_intents(): the file only,
    # so nothing of intents_module is built or bundled.
    logos-intents-module = {
      url = "github:logos-co/logos-intents-module";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };
  };

  outputs = inputs@{ logos-module-builder, logos-intents-module, ... }:
    let
      module = logos-module-builder.lib.mkLogosQmlModule {
        src = ./.;
        configFile = ./metadata.json;
        flakeInputs = inputs;
      };

      # An app whose backend asks for evm.verified_routing.operate through
      # intents_module, for tests/intents.mjs. Not shipped.
      requester = logos-module-builder.lib.mkLogosQmlModule {
        src = ./tests/fixtures/verified_routing_requester;
        configFile = ./tests/fixtures/verified_routing_requester/metadata.json;
        flakeInputs = { inherit logos-module-builder logos-intents-module; };
      };

      # `nix run .#ui-tests` with the requester installed beside the app.
      withRequester = system: apps:
        let pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
        in apps // {
          ui-tests = {
            type = "app";
            program = "${pkgs.writeShellScript "verified-proxy-ui-tests" ''
              exec ${apps.ui-tests.program} --module ${requester.packages.${system}.install} "$@"
            ''}";
          };
        };

      # evm.verified_routing.operate through intents_module: the backend module
      # takes deliveries (the glue refuses them all when VerifiedProxyBackend has
      # no deliver()), and its own metadata.json, which intents_module reads,
      # provides the intent as a hand-off.
      intentProvider = system:
        let
          pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
          lm = logos-module-builder.inputs.logos-module.packages.${system}.default;
          app = module.packages.${system}.default;
          ext = if pkgs.stdenv.hostPlatform.isDarwin then "dylib" else "so";
        in pkgs.runCommand "verified-proxy-ui-intent-provider" { nativeBuildInputs = [ pkgs.jq lm ]; } ''
          set -euo pipefail
          plugin=${app}/lib/verified_proxy_ui_backend_plugin.${ext}
          methods=$(lm methods "$plugin" --json | jq -c '[.[].name]')
          test "$methods" = '["view_endpoint","deliver"]' \
            || { echo "FAIL: the backend module's methods are $methods"; exit 1; }
          rc=0
          grep -aq "has no QString deliver" "$plugin" || rc=$?
          case $rc in
            0) echo "FAIL: VerifiedProxyBackend has no deliver(), so every delivery is refused"; exit 1 ;;
            1) ;;
            *) echo "FAIL: grep failed ($rc)"; exit 1 ;;
          esac
          echo "PASS: the backend module hands deliveries to VerifiedProxyBackend::deliver()"
          jq -e '.provides | any(.intent == "evm.verified_routing.operate" and .handoff == true)' \
            ${app}/lib/verified_proxy_ui_backend/metadata.json > /dev/null \
            || { echo "FAIL: the backend's metadata.json does not provide the hand-off"; exit 1; }
          echo "PASS: the backend's metadata.json provides evm.verified_routing.operate"
          touch $out
        '';

      # tests/backend: VerifiedProxyBackend itself against fakes of the SDK the builder generates:
      # deliver(), with intents_module failing or refusing the answer, the unload waiting for the
      # answers and starting nothing new, the lifecycle slots called again before the module
      # answers or after a failed poll, a stop that is never answered, and network-table and
      # stored-config reads that fail before one succeeds.
      backendTests = system:
        let pkgs = logos-module-builder.inputs.nixpkgs.legacyPackages.${system};
        in pkgs.stdenv.mkDerivation {
          name = "verified-proxy-ui-backend-tests";
          src = ./.;
          nativeBuildInputs = [ pkgs.cmake pkgs.ninja ];
          buildInputs = [ pkgs.qt6.qtbase pkgs.qt6.qtremoteobjects ];
          dontWrapQtApps = true;
          cmakeDir = "../tests/backend";
          doCheck = true;
          checkPhase = "./config_test && ./deliver_test && ./lifecycle_test && ./networks_test && ./unload_test";
          installPhase = "touch $out";
        };
    in
    module // {
      apps = builtins.mapAttrs (system: apps:
        if system == "x86_64-windows" || !(apps ? ui-tests) then apps else withRequester system apps)
        module.apps;
      checks = builtins.mapAttrs
        (system: checks: if system == "x86_64-windows" then checks
                         else checks // { intent-provider = intentProvider system;
                                          backend-tests = backendTests system; })
        module.checks;
    };
}
