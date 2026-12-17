const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const tick = () => new Promise((resolve) => setImmediate(resolve));
const quiet = { error() {} };

async function renderer({ initial = false, nativeEventFirst = false } = {}) {
  const plugin = fs.readFileSync(
    path.join(__dirname, "../src/plugin.js"),
    "utf8",
  );
  const start = plugin.indexOf("  const FULLSCREEN_TOGGLE_COOLDOWN =");
  const end = plugin.indexOf("  function initInputManager()", start);
  assert.ok(start >= 0 && end > start, "Fullscreen implementation is missing");
  const listeners = new Map();
  const changes = [];
  const timers = [];
  let clock = 1000;
  let notify;
  let unsubscribed = 0;
  const document = { activeElement: null };
  const window = {
    addEventListener: (name, fn) => listeners.set(name, fn),
    removeEventListener: (name) => listeners.delete(name),
    electronAPI: {
      getWindowFullscreen: async () => initial,
      setWindowFullscreen: async (enabled) => {
        changes.push(enabled);
        if (nativeEventFirst) notify(enabled);
        return nativeEventFirst ? !enabled : enabled;
      },
      onWindowFullscreenChanged(fn) {
        notify = fn;
        return () => unsubscribed++;
      },
    },
  };
  vm.runInNewContext(
    plugin.slice(start, end) + "\nsetupWindowFullscreenHotkeys();",
    {
      window,
      document,
      console: quiet,
      Date: { now: () => clock },
      setTimeout: (fn) => timers.push(fn),
    },
  );
  await tick();
  return {
    changes,
    window,
    document,
    listeners,
    unsubscribed: () => unsubscribed,
    notify: (state) => notify(state),
    async key(code, extra = {}) {
      let prevented = false;
      const event = {
        code,
        isTrusted: true,
        preventDefault() {
          prevented = true;
        },
        stopImmediatePropagation() {},
        ...extra,
      };
      listeners.get("keydown")(event);
      await tick();
      clock += 400;
      return prevented;
    },
  };
}

test("F toggles the Electron window and Escape exits fullscreen before back navigation", async () => {
  const app = await renderer();
  assert.equal(await app.key("KeyF", { key: "а" }), true);
  assert.deepEqual(app.changes, [true]);
  app.notify(true);
  assert.equal(await app.key("Escape"), true);
  assert.deepEqual(app.changes, [true, false]);
  app.notify(false);
  assert.equal(await app.key("Escape"), false);
  assert.equal(app.changes.length, 2);
});

test("Fullscreen keyboard controls preserve input, modifiers and repeated keys", async () => {
  const app = await renderer();
  for (const extra of [
    { ctrlKey: true },
    { altKey: true },
    { metaKey: true },
    { shiftKey: true },
    { isTrusted: false },
  ])
    assert.equal(await app.key("KeyF", extra), false);
  assert.equal(await app.key("KeyF", { repeat: true }), true);
  for (const active of [
    { matches: () => true },
    { matches: () => false, isContentEditable: true },
  ]) {
    app.document.activeElement = active;
    assert.equal(await app.key("KeyF"), false);
    assert.equal(await app.key("Escape"), false);
  }
  assert.deepEqual(app.changes, []);
});

test("Native fullscreen transitions win over a stale immediate IPC result", async () => {
  const app = await renderer({ nativeEventFirst: true });
  await app.key("KeyF");
  assert.equal(await app.key("Escape"), true);
  assert.deepEqual(app.changes, [true, false]);
  app.window.__lampaWindowFullscreenKeys.destroy();
  assert.equal(app.listeners.has("keydown"), false);
  assert.equal(app.unsubscribed(), 1);
});

test("Fullscreen IPC reads and sets native state without duplicate transitions", () => {
  const handlers = new Map();
  const module = { exports: {} };
  let state = false;
  let transitions = 0;
  let window = {
    isFullScreen: () => state,
    setFullScreen(enabled) {
      state = enabled;
      transitions++;
    },
  };
  vm.runInNewContext(
    fs.readFileSync(
      path.join(__dirname, "../src/modules/ipcHandlers/windowHandlers.js"),
      "utf8",
    ),
    {
      module,
      require(name) {
        if (name === "electron")
          return {
            ipcMain: { on() {}, handle: (name, fn) => handlers.set(name, fn) },
          };
        if (name === "../storeManager") return {};
        throw new Error(name);
      },
    },
  );
  module.exports(() => window);
  assert.equal(handlers.get("get-window-fullscreen")(), false);
  assert.equal(handlers.get("set-window-fullscreen")({}, true), true);
  assert.equal(handlers.get("set-window-fullscreen")({}, true), true);
  assert.equal(transitions, 1);
  window = null;
  assert.equal(handlers.get("get-window-fullscreen")(), false);
  assert.equal(handlers.get("set-window-fullscreen")({}, true), false);
});
