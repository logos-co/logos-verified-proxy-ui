// evm.verified_routing.operate through intents_module: another app's backend
// asks (tests/fixtures/verified_routing_requester, which `nix run .#ui-tests`
// installs beside this app), the person confirms the chooser, Basecamp raises
// this app, and VerifiedProxyBackend::deliver answers the hand-off.
import { readdirSync, readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

const APP = "verified_proxy_ui";
const REQUESTER = "verified_routing_requester";

function sessionLog() {
  const logs = join(process.env.BASECAMP_TEST_USER_DIR, "logs");
  const file = readdirSync(logs).filter((f) => /^basecamp_.*\.log$/.test(f)).sort().pop();
  if (!file) throw new Error(`no session log in ${logs}`);
  return readFileSync(join(logs, file), "utf8");
}

async function find(app, objectName) {
  return ((await app.findByProperty("objectName", objectName)).matches ?? [])[0] ?? null;
}

async function requireObject(app, objectName, timeout = 30000) {
  let match = null;
  await app.waitFor(async () => {
    match = await find(app, objectName);
    if (!match) throw new Error(`no ${objectName}`);
  }, { timeout, interval: 250, description: `${objectName} to exist` });
  return match;
}

async function evalOn(app, objectName, expression) {
  const match = await requireObject(app, objectName);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(`evaluate("${expression}") on ${objectName}: ${res.error}`);
  return res.result;
}

async function click(app, objectName) {
  const target = await requireObject(app, objectName);
  await app.inspector.send("click", { objectId: target.id });
}

async function waitForValue(app, objectName, expression, expected, description, timeout = 15000) {
  let last;
  await app.waitFor(async () => {
    last = await evalOn(app, objectName, expression);
    if (last !== expected) throw new Error(`${expression}: ${last}`);
  }, { timeout, interval: 250, description });
}

// Basecamp's sidebar anchors live in its own engine, where `backend` is.
async function showApp(app, name) {
  await click(app, `sidebar.app.${name}`);
  await waitForValue(app, `sidebar.app.${REQUESTER}`, "backend.currentVisibleApp", name, `${name} in front`);
}

async function confirmChooser(app) {
  await app.waitFor(async () => {
    const dialog = await find(app, "intentChooserDialog");
    const open = dialog && (await app.inspector.send("evaluate", { objectId: dialog.id, expression: "visible" })).result;
    if (open !== true) throw new Error("no chooser");
  }, { timeout: 15000, interval: 250, description: "the chooser" });
  await click(app, "intentChooserConfirm");
}

test("intents: the app's and the requester's backends are up", async (app) => {
  await waitForValue(app, "verifiedProxyRoot", "d.ready && d.networks.length > 0", true,
    "verified_proxy_ui's backend to reach verified_proxy_module", 60000);
  await showApp(app, REQUESTER);
  await waitForValue(app, "requester.status", "text", "Status: idle", "the requester's backend", 60000);
});

test("intents: evm.verified_routing.operate raises the app, and the backend answers ok", async (app) => {
  await click(app, "requester.ask");
  await confirmChooser(app);
  await waitForValue(app, `sidebar.app.${REQUESTER}`, "backend.currentVisibleApp", APP, "verified_proxy_ui raised");
  await waitForValue(app, "requester.status", "text", "Status: #1 ok", "the requester's result");
  await waitForValue(app, "verifiedProxyRoot",
    `logView.text.split("\\n").indexOf("opened by ${REQUESTER}_backend") >= 0`, true,
    "the view to say who asked");
  const dropped = sessionLog().split("\n").find((l) => l.includes(`dropped a response from ${APP}_backend`));
  if (dropped) throw new Error(dropped);
});

run();
