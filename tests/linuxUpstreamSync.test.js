const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const { EventEmitter } = require("node:events");

const quiet = { log() {}, warn() {}, error() {} };
function load(file, mocks, processMock) {
  const module = { exports: {} };
  vm.runInNewContext(
    fs.readFileSync(path.join(__dirname, "..", file), "utf8"),
    {
      module,
      process: processMock,
      console: quiet,
      require: (name) =>
        Object.hasOwn(mocks, name) ? mocks[name] : require(name),
    },
  );
  return module.exports;
}

function startup(platform, env) {
  const paths = new Map();
  const switches = new Map();
  const input = { platform, env: { ...env }, argv: ["--user-data-dir=/qa"] };
  const app = {
    commandLine: { appendSwitch: (name, value) => switches.set(name, value) },
    setPath: (name, value) => paths.set(name, value),
    whenReady: () => ({ then() {} }),
    on() {},
  };
  load(
    "src/main.js",
    {
      electron: { app },
      "node:path": path.posix,
      "./modules/appLifecycle": {
        setupAppLifecycle() {
          // This runs before GTK starts, after the startup environment fix.
          if (platform === "linux") {
            assert.notEqual(input.env.GTK_IM_MODULE?.toLowerCase(), "steam");
            assert.notEqual(input.env.QT_IM_MODULE?.toLowerCase(), "steam");
          }
        },
      },
      "./modules/windowManager": {},
      "./modules/autoUpdater": {},
      "./modules/ipcHandlers": { registerIpcHandlers() {} },
      "./modules/torrServerManager": {},
      "./modules/autoStartManager": {},
      "./modules/playerOptionsInterceptor": {},
      "./modules/mpv/testMode": {},
    },
    input,
  );
  return { env: input.env, paths, switches };
}

test("Steam input modules are removed on Linux before lifecycle initialization", () => {
  const { env, paths, switches } = startup("linux", {
    GTK_IM_MODULE: "Steam",
    QT_IM_MODULE: "sTeAm",
    KEEP: "unchanged",
  });
  assert.equal(env.GTK_IM_MODULE, undefined);
  assert.equal(env.QT_IM_MODULE, undefined);
  assert.equal(env.KEEP, "unchanged");
  assert.equal(paths.get("userData"), "/qa");
  assert.equal(paths.get("sessionData"), "/qa");
  assert.equal(switches.has("disable-gpu-sandbox"), false);
});

test("Other Linux input modules and non-Linux environments are preserved", () => {
  assert.equal(
    startup("linux", { GTK_IM_MODULE: "ibus" }).env.GTK_IM_MODULE,
    "ibus",
  );
  for (const platform of ["win32", "darwin"]) {
    const { env } = startup(platform, {
      GTK_IM_MODULE: "Steam",
      QT_IM_MODULE: "Steam",
    });
    assert.equal(env.GTK_IM_MODULE, "Steam");
    assert.equal(env.QT_IM_MODULE, "Steam");
  }
});

function flatpak(env) {
  return load(
    "src/modules/utils/flatpak.js",
    {
      path: path.posix,
      os: { homedir: () => "/home/fallback" },
    },
    { env },
  );
}

test("Player discovery finds Flatpak VLC, MPV and MPC-QT and authorizes only discovered paths", async () => {
  const env = { HOME: "/home/deck", XDG_DATA_HOME: "/custom/data" };
  const files = new Map([
    ["vlc", "/var/lib/flatpak/exports/bin/org.videolan.VLC"],
    ["mpv", "/custom/data/flatpak/exports/bin/io.mpv.Mpv"],
    ["mpc_qt", "/custom/data/flatpak/exports/bin/io.github.mpc_qt.mpc-qt"],
  ]);
  const finder = load(
    "src/modules/playerFinder.js",
    {
      path: path.posix,
      fs: {
        existsSync: (value) => [...files.values()].includes(value),
        statSync: () => ({ isFile: () => true }),
      },
      "./storeManager": { get: (_key, fallback) => fallback },
      "./utils/flatpak": flatpak(env),
    },
    { platform: "linux", env },
  );
  await finder.findAllPlayers();
  for (const [id, file] of files) {
    assert.equal((await finder.findPlayer(id)).path, file);
    assert.equal(finder.isAuthorizedPlayerPath(file), true);
  }
  assert.equal(finder.isAuthorizedPlayerPath("/tmp/org.videolan.VLC"), false);
});

async function launch(cmd, platform, env) {
  // Use the real IPC registration, authorization and spawn path with OS dependencies mocked.
  const listeners = new Map();
  const spawned = [];
  const sent = [];
  const register = load(
    "src/modules/ipcHandlers/processHandlers.js",
    {
      electron: {
        app: { once() {} },
        ipcMain: { on: (name, fn) => listeners.set(name, fn) },
      },
      path: path.posix,
      which: async (value) => value,
      child_process: {
        spawn(value, args) {
          spawned.push({ cmd: value, args });
          return new EventEmitter();
        },
      },
      "../utils/flatpak": flatpak(env),
      "../playerFinder": {
        isAuthorizedPlayerPath: () => false,
        isUaPlayerPath: () => false,
      },
      "../uaPlayerSessionBridge": {},
    },
    { platform, env },
  );
  register();
  await listeners.get("child-process-spawn")(
    { sender: { send: (...args) => sent.push(args) } },
    "player",
    cmd,
    ["https://example.test/video"],
    {},
  );
  return { spawned, sent };
}

test("Flatpak players launch from system and XDG user export directories", async () => {
  for (const cmd of [
    "/var/lib/flatpak/exports/bin/org.videolan.VLC",
    "/home/deck/.local/share/flatpak/exports/bin/io.mpv.Mpv",
    "/custom/data/flatpak/exports/bin/io.github.mpc_qt.mpc-qt",
  ]) {
    const { spawned, sent } = await launch(cmd, "linux", {
      HOME: "/home/deck",
      XDG_DATA_HOME: cmd.startsWith("/custom") ? "/custom/data" : undefined,
    });
    assert.equal(spawned.length, 1, cmd);
    assert.equal(spawned[0].cmd, cmd);
    assert.equal(sent.length, 0);
  }
});

test("Flatpak authorization rejects other paths, IDs, case and non-Linux hosts", async () => {
  for (const [cmd, platform] of [
    ["/tmp/org.videolan.VLC", "linux"],
    ["/var/lib/flatpak/exports/bin/org.unknown.Player", "linux"],
    ["/var/lib/flatpak/exports/bin/org.videolan.vlc", "linux"],
    ["/var/lib/flatpak/exports/bin/org.videolan.VLC", "win32"],
    ["/var/lib/flatpak/exports/bin/org.videolan.VLC", "darwin"],
  ]) {
    const { spawned, sent } = await launch(cmd, platform, {
      HOME: "/home/deck",
    });
    assert.equal(spawned.length, 0, `${platform}: ${cmd}`);
    assert.match(sent[0][0], /spawn-error/);
  }
});
