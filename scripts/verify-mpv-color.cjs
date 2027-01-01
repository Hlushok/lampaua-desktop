const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const http = require("node:http");
const { spawnSync } = require("node:child_process");

async function main() {
  if (process.argv[2] !== "--child") {
    const [electron, addon] = process.argv.slice(2);
    assert.ok(electron && addon, "Pass Electron and the actual packaged addon");
    const result = spawnSync(
      path.resolve(electron),
      [
        __filename,
        "--child",
        path.resolve(addon),
        ...(process.argv.includes("--allow-no-hardware")
          ? ["--allow-no-hardware"]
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
        timeout: 60000,
      },
    );
    if (result.error) throw result.error;
    assert.equal(result.status, 0, result.stderr || result.stdout);
    console.log(result.stdout.trim());
    return;
  }

  const native = require(process.argv[3]);
  const fixtures = path.resolve(__dirname, "../tests/fixtures/video-color");
  const names = ["neutral-1080p-h264.mp4", "neutral-2160p-hevc-hdr.mp4"];
  const server = http.createServer((req, res) => {
    const name = req.url.slice(1);
    if (!names.includes(name)) return res.writeHead(404).end();
    const file = path.join(fixtures, name);
    const size = fs.statSync(file).size;
    const range = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || "");
    const start = range ? Number(range[1]) : 0;
    const end = range?.[2] ? Math.min(size - 1, Number(range[2])) : size - 1;
    if (start > end || start >= size) return res.writeHead(416).end();
    res.writeHead(range ? 206 : 200, {
      "Content-Type": "video/mp4",
      "Content-Length": end - start + 1,
      "Accept-Ranges": "bytes",
      ...(range ? { "Content-Range": `bytes ${start}-${end}/${size}` } : {}),
    });
    fs.createReadStream(file, { start, end }).pipe(res);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const results = [];
  try {
    for (const name of names) {
      for (const mode of ["d3d11", "software"]) {
        const width = 256;
        const height = 180;
        let player;
        try {
          player =
            mode === "d3d11"
              ? await native.createD3d11Player({
                  width,
                  height,
                  previewStart: 0,
                })
              : new native.MpvPlayer({
                  mode: "software",
                  preview: true,
                  start: 0,
                });
        } catch (error) {
          if (
            mode === "d3d11" &&
            process.argv.includes("--allow-no-hardware") &&
            /D3D11 hardware device failed|D3D11 software adapter is not a hardware device/.test(
              String(error),
            )
          ) {
            results.push({
              fixture: name,
              mode,
              skipped:
                "D3D11 hardware unavailable; real-device acceptance still required",
            });
            continue;
          }
          throw error;
        }
        try {
          let dirty = false;
          let loaded = false;
          let frames = 0;
          player.setUpdateCallback(() => {
            dirty = true;
          });
          player.open(
            `http://127.0.0.1:${server.address().port}/${name}`,
            [],
            "auto",
          );
          const deadline = Date.now() + 8000;
          while (Date.now() < deadline && frames < 2) {
            for (const event of player.pollEvents()) {
              assert.ok(!event.error, `${name}: ${JSON.stringify(event)}`);
              if (event.type === "file-loaded") loaded = true;
            }
            if (dirty && loaded) {
              dirty = false;
              const frame = await (mode === "d3d11"
                ? player.renderPreviewFrame(width, height)
                : player.renderFrame(width, height));
              if (frame) {
                const rgba = Buffer.from(frame.rgba);
                assert.equal(rgba.length, width * height * 4);
                let chromatic = 0;
                // Ignore alpha: software preserves transparent outer bars.
                // All encoded source pixels are neutral. Chroma conversion and
                // dithering may differ by a few code values, never blue/cyan.
                for (let i = 0; i < rgba.length; i += 4) {
                  if (
                    Math.max(rgba[i], rgba[i + 1], rgba[i + 2]) -
                      Math.min(rgba[i], rgba[i + 1], rgba[i + 2]) >
                    6
                  )
                    chromatic++;
                }
                assert.equal(
                  chromatic,
                  0,
                  `${name}/${mode}: ${chromatic} corrupt colored pixels in neutral frame`,
                );
                const black = [
                  ...rgba.subarray(
                    (28 * width + 10) * 4,
                    (28 * width + 10) * 4 + 3,
                  ),
                ];
                assert.ok(
                  black.every((value) => value <= 3),
                  `${name}/${mode}: encoded black became ${black}`,
                );
                // Confirm this is a decoded image, rather than an empty surface.
                const bright = [
                  ...rgba.subarray(
                    (90 * width + 170) * 4,
                    (90 * width + 170) * 4 + 3,
                  ),
                ];
                assert.ok(
                  bright.every((value) => value >= 80),
                  `${name}/${mode}: missing bright grayscale patch ${bright}`,
                );
                frames++;
              }
            }
            await new Promise((resolve) => setTimeout(resolve, 10));
          }
          assert.ok(frames >= 1, `${name}/${mode}: no decoded frames`);
          results.push({
            fixture: name,
            mode,
            frames,
            neutral: true,
            black: true,
          });
        } finally {
          await player.destroy();
        }
      }
    }
  } finally {
    server.closeAllConnections();
    await new Promise((resolve) => server.close(resolve));
  }
  console.log(JSON.stringify({ colorRegressionPassed: true, results }));
}

main().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
