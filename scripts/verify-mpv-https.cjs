// Reproduce issue #52 without plugins, credentials, a certificate or media.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const net = require("node:net");
const { spawnSync } = require("node:child_process");

async function main() {
  if (process.argv[2] !== "--child") {
    const [electron, addon] = process.argv.slice(2);
    assert.ok(electron && addon, "Pass Electron and its actual packaged addon");
    const result = spawnSync(
      path.resolve(electron),
      [
        __filename,
        "--child",
        path.resolve(addon),
        ...(process.argv.includes("--software-only")
          ? ["--software-only"]
          : []),
      ],
      {
        env: {
          ...process.env,
          ELECTRON_RUN_AS_NODE: "1",
          PATH:
            path.dirname(path.resolve(addon)) +
            path.delimiter +
            process.env.PATH,
        },
        windowsHide: true,
        encoding: "utf8",
        timeout: 120000,
      },
    );
    if (result.error) throw result.error;
    assert.equal(
      result.status,
      0,
      result.stderr ||
        result.stdout ||
        `Native process exited ${result.status}`,
    );
    console.log(result.stdout.trim());
    return;
  }
  const addon = process.argv[3];
  const native = require(addon);
  const crypto = require("node:crypto");
  const dllSha256 = crypto
    .createHash("sha256")
    .update(fs.readFileSync(path.join(path.dirname(addon), "libmpv-2.dll")))
    .digest("hex");
  const results = [];
  for (const mode of process.argv.includes("--software-only")
    ? ["software"]
    : ["software", "d3d11"]) {
    for (let iteration = 1; iteration <= 3; iteration++) {
      let hello = false;
      let received = 0;
      let ended = false;
      let streamError;
      const sockets = new Set();
      const server = net.createServer((socket) => {
        sockets.add(socket);
        socket.on("close", () => sockets.delete(socket));
        socket.on("error", () => {});
        let bytes = Buffer.alloc(0);
        socket.on("data", (chunk) => {
          received += chunk.length;
          bytes = Buffer.concat([bytes, chunk]);
          if (bytes.length >= 6) {
            hello ||= bytes[0] === 0x16 && bytes[1] === 3 && bytes[5] === 1;
            socket.end();
          }
        });
      });
      await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
      let player;
      try {
        player =
          mode === "d3d11"
            ? await native.createD3d11Player({ width: 640, height: 360 })
            : new native.MpvPlayer({ mode: "software" });
        player.open(
          `https://127.0.0.1:${server.address().port}/test.mp4`,
          [],
          "auto",
        );
        player.play();
        const deadline = Date.now() + 10000;
        while (!ended && Date.now() < deadline) {
          for (const event of player.pollEvents()) {
            if (event.type === "end-file") {
              ended = true;
              streamError = event.error;
            }
          }
          await new Promise((resolve) => setTimeout(resolve, 15));
        }
        assert.ok(
          hello,
          `${mode}/${iteration}: no TLS ClientHello before stream error`,
        );
        assert.ok(
          ended && streamError,
          `${mode}/${iteration}: expected clean stream-open failure`,
        );
        results.push({
          mode,
          iteration,
          clientHello: true,
          receivedBytes: received,
          expectedStreamError: streamError,
        });
      } finally {
        if (player) await player.destroy();
        for (const socket of sockets) socket.destroy();
        await new Promise((resolve) => server.close(resolve));
      }
    }
  }
  console.log(
    JSON.stringify({
      httpsInitializationPassed: true,
      cpu: require("node:os").cpus()[0]?.model,
      dllSha256,
      results,
    }),
  );
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
