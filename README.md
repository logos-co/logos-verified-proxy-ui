# logos-verified-proxy-ui

Basecamp panel for [`verified_proxy_module`](https://github.com/logos-co/logos-verified-proxy-module):
configure it, start and stop it, watch its state, and make verified calls.

A `ui_qml` module — a QML view (`src/qml/Main.qml`) over a small C++ backend
(`src/VerifiedProxyBackend.{h,cpp}`) whose QML-facing surface is the QtRO
contract in `src/VerifiedProxyBackend.rep`.

```bash
nix build && nix build '.#lgx'
```

## Four decisions worth knowing

**The panel is built from `Logos.Controls` on `Logos.Theme`.** Nothing declares
that dependency, and nothing needs to: the design system is compiled into the
*host* binary as static `qt_add_qml_module` targets registered under
`qrc:/qt/qml`, and a `ui_qml` view is loaded by the host's own `QQmlEngine` (a
`QQuickWidget` in Basecamp) — `ui-host` has no `QQmlEngine` at all. So there is
no input in `flake.nix`, no key in `metadata.json`, and nothing staged into the
`.lgx`. Two things will break it at *runtime* rather than at build time: shipping
your own `src/qml/qmldir` (the builder generates one carrying this module's
private URI, and overwriting it lets Qt's process-global type cache cross-match
another plugin's same-named types), and creating a `src/qml/Logos/` directory
(the host's `RestrictedUrlInterceptor` reserves that prefix case-insensitively).

**State is polled, not subscribed.** A UI plugin's event subscription is
one-shot and is refused outright if it is armed before the registry handshake,
with no retry — so a panel built on subscriptions silently shows nothing when it
loses that race. `status()` is cheap and never touches the proxy thread, so the
backend polls it every 2s instead. Simpler, and immune to that race.

**Every module call is asynchronous.** `start()` blocks inside the module until
the light client bootstraps — up to `startTimeoutMs`, 120s by default. Calling
it synchronously would freeze the UI for that whole time, so the backend uses
the generated `*AsyncResult` twins throughout. The consumer-side timeouts are
deliberately *longer* than the module's own (150s vs 120s for start), so the
module's real error message wins the race rather than a bare transport timeout.

**The form constrains what can be typed.** `network` is a dropdown of exactly
`sepolia`/`mainnet`/`hoodi`, because any other value reaches a `quit()` inside
the Nim library and would take the whole host process down. `keepAlive` never
preselects `off`, and warns when chosen: without a heartbeat the verified head
goes *backwards* (measured: −39 blocks over a 5-minute idle).

## Using it

Pick where the beacon (light-client) data comes from: **beacon_api_module**, the
default, uses the providers enabled there for the chain, read when the proxy
starts and shown while it runs; **custom URL** uses the one URL you type. Set the
execution URL, press **Fetch finalized** to pull a trusted block root (from
beacon_api_module's https providers, or from the custom URL), then press
**Start**. The form comes back as it was last applied, from the config the
module stores; until that has been read the form is read-only and Start waits,
since Start stores the form. The panel shows state, chain id, head block,
and the time since that head was verified, with the raw `status()` payload behind
a toggle. When a running proxy has no head after 30 seconds, its head is over
60 seconds old, or keep-alive is off, the panel shows a warning consistent with
the verified-routing gate used by Wallet and Uniswap. It also warns when the
module could not save the light-client checkpoint, since a restart then
bootstraps from the trusted root again.

The execution provider must support `eth_getProof`, and state-reading calls
(`eth_getBalance`, `eth_getCode`) additionally need a provider whose proof
window reaches the light client's finalized header — free public endpoints
generally do not. Proof-free calls (`eth_blockNumber`, `eth_chainId`,
`eth_gasPrice`, `eth_getBlockByNumber`) work anywhere.

Tick **serve on 127.0.0.1** to have the module expose its own JSON-RPC endpoint;
the URL then appears in the header and via `localEndpoint()`.

## Intents

The app **provides** `evm.verified_routing.operate`, a hand-off: being brought
here is the request, so it is answered at once. Only the backend answers it,
when `intents_module` delivers it (`VerifiedProxyBackend::deliver`). The view
doesn't answer on Basecamp's QML intent path, so an app that asks from its view
(`logos.request`) gets no answer: ask from your backend. CI fails if the view
asks or answers an intent itself. The answer is sent once: if the call fails, or
`intents_module` refuses it because it no longer holds the delivery, the backend
logs it and doesn't send it again. A request that comes as the app unloads is
answered `failed`, and the unload waits until `intents_module` has replied to
every answer, or the call has timed out; once it is done, a request is refused,
as the host may tear the backend down before an answer could go out. Once the
app unloads the backend starts nothing new. `tests/intents.mjs` asks from another app's
backend, `tests/fixtures/verified_routing_requester`, which `nix run .#ui-tests`
installs beside this app.

## UI tests

`nix run .#ui-tests` runs `tests/*.mjs` in Basecamp: the backend loads as a core
module (`backend-module.mjs`), `evm.verified_routing.operate` goes through
`intents_module` (`intents.mjs`), and at a phone's width nothing on the page
passes the view's edge, and every dropdown is a sheet (`narrow-width.mjs`). The
`intent-provider` check builds the backend and checks that it takes
`intents_module`'s deliveries. `backend-tests` (`tests/backend`, in CI) builds
`VerifiedProxyBackend` against fakes of the SDK the builder generates and drives
`deliver()`, with `intents_module` taking, failing and refusing the answer, and
unloads with answers still out, after which nothing new starts. It also calls
Start and Stop again before the module answers: a lifecycle call in flight
refuses another, as the view's disabled buttons do, until its own reply (the SDK
answers every call once, by its reply, a timeout or as abandoned), not a failed
status poll or the watchdog. It also fails the first reads of the network table
and of the stored config, which the backend asks for again until one succeeds;
the form and Start wait for both:

```bash
nix run .#ui-tests
nix build .#checks.aarch64-darwin.intent-provider
nix build .#checks.aarch64-darwin.backend-tests
```

## Pre-flight checks

`nix build` proves nothing about the QML: the builder only copies `src/qml`, so
it is green for `import Logos.Thmee`. An unresolved import takes down the *whole*
view, and the only message that names the real cause goes to `qWarning` — the
macOS unified log for a desktop-launched app, not any terminal you are watching.
Run these instead. `DS` points at the design system's source tree; use the
oldest revision you must satisfy, since the host, not this repo, decides which
one is loaded.

```bash
DS=../logos-design-system/src/qml
QTQML=$(dirname $(dirname $(readlink -f $(command -v qmllint))))/lib/qt-6/qml
qmllint -I "$QTQML" -I "$DS" -W 0 --unqualified disable src/qml/Main.qml
```

`-W 0` is what makes warnings set the exit code; `--unqualified disable` is
required because `logos` is a host-injected context property qmllint cannot see.
This catches unresolved imports and misspelled type names — but **not** misspelled
theme tokens: `Theme.palette` is declared `var`, so `Theme.palette.nonsense`
evaluates to `undefined` silently, with no error and no warning. Check those by eye.

Then instantiate it for real, which catches what the linter cannot — style
customization rejections and missing runtime properties:

```bash
QT_QUICK_CONTROLS_STYLE=Basic QT_QPA_PLATFORM=offscreen qml -I "$QTQML" -I "$DS" src/qml/Main.qml
```

Forcing the `Basic` style is load-bearing: under the native macOS style the
design system's own `contentItem` overrides are rejected. Both hosts already set
it, but a bare `qml` does not. If icons report *"Unsupported image format"*, your
`qml` has no Qt SVG plugin — add `QT_PLUGIN_PATH` from a **matching** qtsvg
version; mixing Qt minor versions produces far more confusing failures.

Neither gate exercises the sandbox or the host's real design-system revision, so
finish by installing the `.lgx` and launching Basecamp from a terminal with
`QT_FORCE_STDERR_LOGGING=1`.
