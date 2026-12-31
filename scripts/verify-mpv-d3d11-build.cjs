const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const YAML = require("yaml");

function verify(workflow) {
  assert.deepEqual(Object.keys(workflow.on), ["workflow_dispatch"]);
  const inputs = workflow.on.workflow_dispatch.inputs;
  assert.deepEqual(inputs.variant.options, [
    "baseline",
    "d3d11",
    "d3d11-next",
    "d3d11-refresh",
  ]);
  assert.equal(inputs.variant.default, "baseline");
  assert.deepEqual(workflow.permissions, { contents: "read" });
  const job = workflow.jobs.build;
  assert.equal(job.needs, "environment");
  const environment = workflow.jobs.environment;
  assert.equal(environment["runs-on"], "ubuntu-24.04");
  assert.equal(environment["timeout-minutes"], 5);
  assert.equal(environment.outputs.image, "${{ steps.image.outputs.image }}");
  const image = environment.steps.find((step) => step.id === "image");
  assert.equal(image.env.MPV_VARIANT, "${{ inputs.variant }}");
  assert.equal(
    image.run,
    'python3 scripts/mpv/verify_container_image.py --variant "$MPV_VARIANT"',
  );
  assert.equal(job["runs-on"], "ubuntu-24.04");
  assert.equal(job["timeout-minutes"], 360);
  assert.equal(job.container.image, "${{ needs.environment.outputs.image }}");
  assert.equal(job.env.LAMPAUA_MPV_VARIANT, "${{ inputs.variant }}");
  assert.equal(
    job.env.MPV_WORK,
    variantExpression(
      ".cache/libmpv-own",
      ".cache/libmpv-own-d3d11",
      ".cache/libmpv-own-d3d11-next",
    ),
  );
  assert.equal(
    job.env.MPV_OUTPUT,
    variantExpression(
      "dist/libmpv-own",
      "dist/libmpv-own-d3d11",
      "dist/libmpv-own-d3d11-next",
    ),
  );
  assert.equal(
    job.env.MPV_CONFIG,
    variantExpression(
      "build/libmpv-source-build.json",
      "build/libmpv-source-build.d3d11.json",
      "build/libmpv-source-build.d3d11-next.json",
    ),
  );
  const checkout = job.steps.find((step) =>
    step.uses?.startsWith("actions/checkout@"),
  );
  assert.equal(checkout.with["persist-credentials"], false);
  const preflight = job.steps.find((step) =>
    step.run?.includes("preflight_environment.py"),
  );
  assert.equal(preflight.if, "inputs.variant != 'baseline'");
  assert.match(preflight.run, /--config "\$MPV_CONFIG"/);
  const checks = job.steps.findIndex((step) =>
    step.run?.includes("unittest discover"),
  );
  assert.ok(job.steps.indexOf(preflight) > job.steps.indexOf(checkout));
  assert.ok(job.steps.indexOf(preflight) < checks);
  const commands = job.steps
    .filter((step) => step.run)
    .map((step) => step.run)
    .join("\n");
  assert.match(
    commands,
    /python3 -m unittest discover -s scripts\/mpv -p ['"]test_\*\.py['"]/,
  );
  assert.doesNotMatch(
    commands,
    /gh release|git push|release:|--publish|curl.*(?:upload|releases)/,
  );
  for (const phase of ["inputs", "compile"]) {
    const step = job.steps.find(
      (item) => item.env?.LAMPAUA_MPV_PHASE === phase,
    );
    assert.equal(step.env.LAMPAUA_MPV_TARGET, "${{ inputs.target }}");
    assert.equal(
      step.env.LAMPAUA_MPV_VARIANT,
      undefined,
      "Variant must not override the job selection",
    );
    assert.match(step.run, /bash scripts\/mpv\/build-libmpv\.sh/);
  }
  const uploads = job.steps.filter((step) =>
    step.uses?.startsWith("actions/upload-artifact@"),
  );
  assert.equal(uploads.length, 3);
  const sdk = uploads.find((step) => step.with["retention-days"] === 30);
  assert.equal(
    sdk.with.name,
    variantExpression(
      "lampaua-libmpv-own-x64",
      "lampaua-libmpv-own-x64-d3d11",
      "lampaua-libmpv-own-x64-d3d11-next",
    ),
  );
  assert.equal(sdk.with.path, "${{ env.MPV_OUTPUT }}/");
  assert.equal(sdk.if, "inputs.target == 'mpv'");
  for (const upload of uploads.filter((step) => step !== sdk)) {
    assert.match(upload.with.path, /\$\{\{ env\.MPV_WORK \}\}/);
    assert.doesNotMatch(upload.with.path, /\.cache\/libmpv-own\//);
  }
  const recovery = uploads.find((step) => step.if.startsWith("failure()"));
  assert.equal(
    recovery.with.name,
    variantExpression(
      "lampaua-libmpv-unpackaged-x64",
      "lampaua-libmpv-unpackaged-x64-d3d11",
      "lampaua-libmpv-unpackaged-x64-d3d11-next",
    ),
  );
  const logs = uploads.find((step) => step.if === "always()");
  assert.equal(
    logs.with.name,
    variantExpression(
      "lampaua-libmpv-build-logs",
      "lampaua-libmpv-d3d11-build-logs",
      "lampaua-libmpv-d3d11-next-build-logs",
    ),
  );
  assert.match(
    recovery.if,
    /hashFiles\(format\('\{0\}\/build\/mpv-dev-x86_64-\*\/libmpv-2.dll', env.MPV_WORK\)\)/,
  );
  for (const step of job.steps.filter((item) => item.uses))
    assert.match(
      step.uses,
      /^actions\/(?:checkout@v7\.0\.1|upload-artifact@v7\.0\.2)$/,
    );
}

function variantExpression(baseline, accepted, next) {
  return `\${{ inputs.variant == 'd3d11-refresh' && '${next.replace("d3d11-next", "d3d11-refresh")}' || inputs.variant == 'd3d11-next' && '${next}' || inputs.variant == 'd3d11' && '${accepted}' || '${baseline}' }}`;
}

const root = path.resolve(__dirname, "..");
const baselineConfig = JSON.parse(
  fs.readFileSync(path.join(root, "build/libmpv-source-build.json"), "utf8"),
);
const candidateConfig = JSON.parse(
  fs.readFileSync(
    path.join(root, "build/libmpv-source-build.d3d11.json"),
    "utf8",
  ),
);
assert.notEqual(candidateConfig.container, baselineConfig.container);
const nextConfig = JSON.parse(
  fs.readFileSync(
    path.join(root, "build/libmpv-source-build.d3d11-next.json"),
    "utf8",
  ),
);
assert.match(
  nextConfig.container,
  /^ghcr\.io\/shinchiro\/archlinux@sha256:[a-f0-9]{64}$/,
);
assert.equal(nextConfig.nativeD3d11, true);
assert.deepEqual(nextConfig.sourcePatches, { mpv: [] });
assert.match(
  candidateConfig.container,
  /^ghcr\.io\/shinchiro\/archlinux@sha256:[a-f0-9]{64}$/,
);
const doc = YAML.parseDocument(
  fs.readFileSync(
    path.join(root, ".github/workflows/build-libmpv.yml"),
    "utf8",
  ),
  { uniqueKeys: true },
);
assert.deepEqual(doc.errors, []);
const workflow = doc.toJS();
verify(workflow);
const wrong = structuredClone(workflow);
wrong.on.workflow_dispatch.inputs.variant.default = "d3d11";
assert.throws(() => verify(wrong));
const publication = structuredClone(workflow);
publication.permissions.contents = "write";
assert.throws(() => verify(publication));
const missingPreflight = structuredClone(workflow);
missingPreflight.jobs.build.steps = missingPreflight.jobs.build.steps.filter(
  (step) => !step.run?.includes("preflight_environment.py"),
);
assert.throws(() => verify(missingPreflight));
const wrongImage = structuredClone(workflow);
wrongImage.jobs.build.container.image = candidateConfig.container;
assert.throws(
  () => verify(wrongImage),
  "The candidate image must not replace the baseline image",
);
console.log(
  "D3D11 workflow contract passed: isolated variant, pinned tools, artifacts only",
);
