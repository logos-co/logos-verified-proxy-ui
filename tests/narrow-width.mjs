// At a phone's width the page is one column that scrolls down, and nothing on
// it passes the view's right edge or the edge of the box it sits in: the
// header, the configuration in each of its states (a custom beacon URL,
// keep-alive off, the JSON-RPC port, an error from the module), the state with
// its raw status, and a custom verified call. Every dropdown is a sheet in a
// phone-wide window and a list beside a wide one. Widened again, the labels are
// beside the fields and the buttons in a row. Every test file shares one window
// size, so this narrows the view itself. Run with `nix run .#ui-tests`.
import { resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

// What the app gets in a 390 px window beside Basecamp's sidebar.
const PHONE = 290;
const DROPDOWNS = ["networkBox", "beaconSourceBox", "keepAliveBox", "methodBox"];

// Evaluated in the object's context, so the view's ids resolve.
async function evalOn(app, objectName, expression) {
  const match = ((await app.findByProperty("objectName", objectName)).matches ?? [])[0];
  if (!match) throw new Error(`no ${objectName}`);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(`${expression}: ${res.error}`);
  return res.result;
}

const onView = (app, expression) => evalOn(app, "verifiedProxyRoot", expression);

async function waitUntil(app, expression, description, timeout = 10000) {
  await app.waitFor(async () => {
    if (await onView(app, expression) !== true) throw new Error(`not yet: ${expression}`);
  }, { timeout, interval: 250, description });
}

// The outermost visible items whose right edge passes the view's, or the
// right edge of the bordered box they sit in: a card, a field; and text wider
// than its own box, which is cut off. A sideways scroller's content is its own.
const PAST_THE_EDGE = `(function () {
  var out = [];
  function name(it) {
    return (it.objectName ? it.objectName + " " : "") + String(it).replace(/\\(0x.*$/, "").replace(/_QMLTYPE_\\d+/, "");
  }
  function bordered(it) {
    if (it.border !== undefined && it.border.width > 0) return true;
    var b = it.background;
    return !!b && b.border !== undefined && b.border.width > 0;
  }
  function walk(it, limit, box) {
    if (!it || !it.visible || it.width <= 0) return;
    var right = it.mapToItem(root, 0, 0).x + it.width;
    if (right > limit + 1) {
      out.push(name(it) + " to " + Math.round(right) + " past " + box + " at " + Math.round(limit));
      return;
    }
    if (it.paintedWidth !== undefined && it.paintedWidth > it.width + 1) {
      out.push(name(it) + " text " + Math.round(it.paintedWidth) + " wide in " + Math.round(it.width));
      return;
    }
    if (it.contentWidth !== undefined && it.flickableDirection !== undefined && it.contentWidth > it.width + 1)
      return;
    var inBox = bordered(it);
    for (var i = 0; i < it.children.length; i++)
      walk(it.children[i], inBox ? right : limit, inBox ? name(it) : box);
  }
  walk(root, root.width, "the view");
  return JSON.stringify(out);
})()`;

// Laid out again after a change, then nothing past the edge.
async function nothingPastTheEdge(app, what) {
  let past = [];
  await app.waitFor(async () => {
    past = JSON.parse(await onView(app, PAST_THE_EDGE));
    if (past.length) throw new Error(past.join(", "));
  }, { timeout: 5000, interval: 250, description: `${what} inside the view` });
}

// A dropdown measures its window's overlay as it opens, so that is what is
// narrowed, and then restored. The view doesn't import QtQuick.Controls, so
// the overlay is found among the window's items rather than as Overlay.overlay.
const OVERLAY = `(function () {
  var c = Window.contentItem;
  for (var i = 0; c && i < c.children.length; ++i)
    if (String(c.children[i]).indexOf("QQuickOverlay") === 0) return c.children[i];
  return null;
})()`;

async function openedAsSheet(app, name, windowWidth) {
  const full = await evalOn(app, name, `${OVERLAY}.width`);
  if (typeof full !== "number") throw new Error(`no overlay for ${name}`);
  if (windowWidth) await evalOn(app, name, `${OVERLAY}.width = ${windowWidth}`);
  try {
    await evalOn(app, name, "popup.open()");
    let sheet;
    await app.waitFor(async () => {
      if (await evalOn(app, name, "popup.opened") !== true) throw new Error("not open");
      sheet = await evalOn(app, name, "sheet");
    }, { timeout: 5000, interval: 100, description: `${name} open` });
    return sheet;
  } finally {
    await evalOn(app, name, `popup.close(); ${OVERLAY}.width = ${full}`);
    await app.waitFor(async () => {
      if (await evalOn(app, name, "popup.visible") !== false) throw new Error("still open");
    }, { timeout: 5000, interval: 100, description: `${name} closed` });
  }
}

let fullWidth = 0;

test("narrow width: the view comes up with the module's networks", async (app) => {
  await waitUntil(app, "d.ready && d.networks.length > 0 && networkBox.currentText !== ''",
    "the module's network table", 60000);
  fullWidth = await onView(app, "root.width");
});

test("narrow width: beside a wide window every dropdown is a list", async (app) => {
  for (const name of DROPDOWNS)
    if (await openedAsSheet(app, name, 0) !== false) throw new Error(`${name} is a sheet beside a wide window`);
});

test("narrow width: in a phone-wide window every dropdown is a sheet", async (app) => {
  for (const name of DROPDOWNS)
    if (await openedAsSheet(app, name, 360) !== true) throw new Error(`${name} is not a sheet`);
});

test("narrow width: at a phone's width the page fits, labels above the fields", async (app) => {
  await onView(app, `root.width = ${PHONE}`);
  await nothingPastTheEdge(app, "the page");
  await waitUntil(app, "!configForm.labelsBeside && configForm.buttonRowItem.stacked", "the phone layout", 5000);
});

test("narrow width: a custom beacon URL, keep-alive off and the JSON-RPC port fit", async (app) => {
  await onView(app, "beaconSourceBox.currentIndex = 1; keepAliveBox.currentIndex = 2; httpEnabled.checked = true");
  try {
    await waitUntil(app, "beaconField.visible", "the beacon URL field", 5000);
    await nothingPastTheEdge(app, "the configuration's options");
  } finally {
    await onView(app, "beaconSourceBox.currentIndex = 0; keepAliveBox.currentIndex = 0; httpEnabled.checked = false");
  }
});

test("narrow width: the raw status and a custom call fit", async (app) => {
  await onView(app, "rawStatusScroll.visible = true; methodBox.currentIndex = methodBox.count - 1");
  try {
    await waitUntil(app, "customMethod.visible", "the custom method field", 5000);
    await nothingPastTheEdge(app, "the raw status and the call");
  } finally {
    await onView(app, "rawStatusScroll.visible = false; methodBox.currentIndex = 0");
  }
});

// The module refuses a malformed root and says so, quoting it: one long word.
test("narrow width: the module's error fits", async (app) => {
  const before = await onView(app, "rootField.text");
  await onView(app, `rootField.text = "0x${"9".repeat(80)}"; d.backend.applyAndStart(root.buildConfig())`);
  try {
    await waitUntil(app, "d.backend.lastError.indexOf('trustedBlockRoot') >= 0", "the module's refusal", 30000);
    await nothingPastTheEdge(app, "the error");
  } finally {
    await onView(app, `rootField.text = ${JSON.stringify(before)}`);
  }
});

test("narrow width: widened again, labels beside the fields and the buttons in a row", async (app) => {
  await onView(app, `root.width = ${Math.max(fullWidth, 1100)}`);
  await nothingPastTheEdge(app, "the page");
  await waitUntil(app, "configForm.labelsBeside && !configForm.buttonRowItem.stacked", "the desktop layout", 5000);
  await onView(app, `root.width = ${fullWidth}`);
});

run();
