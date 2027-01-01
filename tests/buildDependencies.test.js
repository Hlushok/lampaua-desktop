const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs/promises");
const os = require("node:os");
const path = require("node:path");
const { createRequire } = require("node:module");

test("builder dependency overrides retain file selection and source archive extraction", async () => {
  const builderRequire = createRequire(require.resolve("app-builder-lib"));
  const tar = builderRequire("tar");
  const { FileMatcher } = builderRequire("./fileMatcher");
  const { createFilter } = builderRequire("./util/filter");
  const root = await fs.mkdtemp(
    path.join(os.tmpdir(), "lampaua-builder-deps-"),
  );
  try {
    const source = path.join(root, "input");
    const output = path.join(root, "output");
    await fs.mkdir(path.join(source, "package/src"), { recursive: true });
    await fs.mkdir(output);
    await fs.writeFile(path.join(source, "package/src/main.js"), "fixture\n");
    const archive = path.join(root, "source.tgz");
    await tar.create(
      { file: archive, cwd: source, gzip: true, portable: true },
      ["package"],
    );
    await tar.extract({ file: archive, cwd: output, strip: 1 });
    assert.equal(
      await fs.readFile(path.join(output, "src/main.js"), "utf8"),
      "fixture\n",
    );
    const matcher = new FileMatcher(source, output, (value) => value, [
      "src/**/*",
      "!src/**/*.map",
    ]);
    const patterns = [];
    matcher.computeParsedPatterns(patterns);
    const filter = createFilter(source, patterns);
    const fileStat = { isDirectory: () => false };
    assert.equal(filter(path.join(source, "src/main.js"), fileStat), true);
    assert.equal(
      filter(path.join(source, "src/nested/player.js"), fileStat),
      true,
    );
    assert.equal(filter(path.join(source, "src/main.js.map"), fileStat), false);
    assert.equal(filter(path.join(source, ".cache/private"), fileStat), false);
  } finally {
    await fs.rm(root, { recursive: true, force: true });
  }
});
