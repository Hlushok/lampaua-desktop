const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const vm = require("node:vm");
const crypto = require("node:crypto");

function fixture(t, { corrupt = false } = {}) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "lampaua-tsr-"));
  t.after(() => fs.rmSync(root, { recursive: true, force: true }));
  const module = { exports: {} };
  const data = Buffer.from("accepted TSR fixture bytes");
  const settings = new Map([
    ["tsVersion", "MatriX.153"],
    ["tsPath", path.join(root, "torrserver/server")],
  ]);
  const release = {
    tag_name: "v0.12.0",
    assets: [
      {
        name: "tsr-linux-x86_64",
        size: data.length,
        digest:
          "sha256:" + crypto.createHash("sha256").update(data).digest("hex"),
      },
    ],
  };
  for (const name of [
    "LICENSE",
    "NOTICE",
    "Go.txt",
    "OxideAV.txt",
    "Rust.txt",
    "Solid.txt",
  ]) {
    release.assets.push({ ...release.assets[0], name });
  }
  vm.runInNewContext(
    fs.readFileSync(
      path.join(__dirname, "../src/modules/tsrManager.js"),
      "utf8",
    ),
    {
      module,
      process: { platform: "linux", arch: "x64" },
      Buffer,
      AbortSignal,
      setTimeout,
      clearTimeout,
      __dirname: path.resolve(__dirname, "../src/modules"),
      require(name) {
        if (name === "./utils/electronNetFetch")
          return {
            electronNetFetch: async () => ({
              ok: true,
              json: async () => release,
            }),
          };
        return require(name);
      },
    },
  );
  const store = {
    get: (key, fallback) => settings.get(key) ?? fallback,
    set: (key, value) => settings.set(key, value),
    delete: (key) => settings.delete(key),
  };
  const manager = new module.exports.TsrManager({
    app: { getPath: () => root },
    store,
    notify() {},
    downloadFile: async (_url, file) =>
      fs.writeFileSync(file, corrupt ? Buffer.alloc(data.length, 0) : data),
  });
  return { manager, settings, root, data, exports: module.exports };
}

test("TSR verifies bytes before installation and preserves MatriX settings", async (t) => {
  const { manager, settings, data } = fixture(t);
  const oldPath = settings.get("tsPath");
  assert.equal((await manager.download()).success, true);
  assert.deepEqual(fs.readFileSync(manager.getPlatformInfo().savePath), data);
  assert.equal(settings.get("tsrVersion"), "v0.12.0");
  assert.equal(settings.get("tsVersion"), "MatriX.153");
  assert.equal(settings.get("tsPath"), oldPath);
});

test("TSR rejects checksum mismatch without replacing an installed executable", async (t) => {
  const { manager, settings } = fixture(t, { corrupt: true });
  const info = manager.getPlatformInfo();
  fs.mkdirSync(info.saveDir, { recursive: true });
  fs.writeFileSync(info.savePath, "previous accepted executable");
  const result = await manager.download();
  assert.equal(result.success, false);
  assert.match(result.message, /сума/);
  assert.equal(
    fs.readFileSync(info.savePath, "utf8"),
    "previous accepted executable",
  );
  assert.equal(fs.existsSync(info.downloadPath), false);
  assert.equal(settings.has("tsrVersion"), false);
});

test("TSR keep-data removal leaves both saved data and MatriX untouched", async (t) => {
  const { manager, settings } = fixture(t);
  await manager.download();
  const info = manager.getPlatformInfo();
  fs.writeFileSync(path.join(info.dataDir, "saved.torrent"), "saved");
  const oldPath = settings.get("tsPath");
  fs.mkdirSync(path.dirname(oldPath), { recursive: true });
  fs.writeFileSync(oldPath, "MatriX");
  assert.equal((await manager.uninstall({ keepData: true })).success, true);
  assert.equal(
    fs.readFileSync(path.join(info.dataDir, "saved.torrent"), "utf8"),
    "saved",
  );
  assert.equal(fs.readFileSync(oldPath, "utf8"), "MatriX");
  assert.equal(fs.existsSync(info.savePath), false);
});

test("TSR matches actual release architectures and does not pretend Windows ARM64 exists", (t) => {
  const {
    exports: { assetName },
  } = fixture(t);
  assert.equal(assetName("win32", "x64"), "tsr-windows-x86_64.zip");
  assert.equal(assetName("win32", "arm64"), null);
  assert.equal(assetName("darwin", "arm64"), "tsr-macos-aarch64");
  assert.equal(assetName("linux", "arm64"), "tsr-linux-aarch64");
});
