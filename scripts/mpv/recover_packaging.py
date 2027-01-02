"""Recover the exact completed issue-52 SDK after its packaging-only failure."""

import argparse
import base64
import json
import os
from pathlib import Path
import shutil
import tarfile
import urllib.request

from capture_source import digest
from package_build import package

RUN = "53298882908"
COMMIT = "c463612037ba76f3b0e8626eaaa227364a28546b"
ARTIFACT = 18470257626
ARTIFACT_DIGEST = "sha256:a3863f6af416017ccb30424bfbefc81fd0da8a4400fa1862712a78680a0c2772"
CONFIG = "build/libmpv-source-build.d3d11-refresh.json"
WORK = Path(".cache/libmpv-own-d3d11-refresh")


def api(endpoint):
    request = urllib.request.Request(
        "https://api.github.com/repos/Hlushok/lampaua-desktop/" + endpoint,
        headers={"Authorization": "Bearer " + os.environ["GH_TOKEN"],
                 "Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def verify(run):
    if run != RUN or os.environ.get("LAMPAUA_MPV_VARIANT") != "d3d11-refresh":
        raise ValueError("Recovery is limited to the preserved issue-52 build")
    source = api(f"actions/runs/{RUN}")
    if (source["status"], source["conclusion"], source["head_sha"], source["path"]) != (
            "completed", "failure", COMMIT, ".github/workflows/build-libmpv.yml"):
        raise ValueError("Unexpected original build provenance")
    artifact = api(f"actions/artifacts/{ARTIFACT}")
    if artifact["expired"] or artifact["digest"] != ARTIFACT_DIGEST or artifact["workflow_run"]["id"] != int(RUN):
        raise ValueError("Preserved artifact identity changed")
    original = api(f"contents/{CONFIG}?ref={COMMIT}")
    if json.loads(base64.b64decode(original["content"])) != json.loads(Path(CONFIG).read_text()):
        raise ValueError("Native build configuration changed since compilation")
    evidence = {"compiledRun": int(RUN), "compiledRepositoryCommit": COMMIT,
                "artifactId": ARTIFACT, "artifactDigest": ARTIFACT_DIGEST,
                "packagingRepositoryCommit": os.environ["GITHUB_SHA"]}
    Path(".cache").mkdir(exist_ok=True)
    Path(".cache/libmpv-recovery-provenance.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print("Verified preserved SDK provenance and unchanged native build configuration")


def recover():
    root = Path.cwd().resolve()
    extracted = root / ".cache/libmpv-recovery" / WORK
    if not extracted.is_dir():
        raise ValueError("Unexpected preserved artifact layout")
    work = root / WORK
    # Environment preflight already creates work/environment.json.
    work.mkdir(parents=True, exist_ok=True)
    for entry in extracted.iterdir():
        destination = work / entry.name
        if destination.exists():
            raise ValueError(f"Recovery would overwrite an existing input: {entry.name}")
        shutil.move(str(entry), str(destination))
    sources = work / "sources"
    # Packaging rechecks the exact vendored Cargo.lock from the original tree.
    # Restore that file from the already captured, checksum-verified source.
    crates = json.loads((sources / "subrandr-crates.tar.json").read_text())
    archive = sources / "subrandr-crates.tar.gz"
    if crates["archive"] != archive.name or digest(archive) != crates["sha256"]:
        raise ValueError("Changed preserved Rust crate source archive")
    subrandr = json.loads((sources / "projects/subrandr.json").read_text())
    tree = work / "trees/subrandr"
    if Path(subrandr["source"]).resolve() != tree.resolve():
        raise ValueError("Unexpected original Rust source location")
    with tarfile.open(archive) as bundle:
        member = bundle.getmember("Cargo.lock")
        if not member.isfile() or member.size > 4 * 1024**2:
            raise ValueError("Invalid preserved Cargo lock")
        lock = bundle.extractfile(member).read()
    tree.mkdir(parents=True, exist_ok=True)
    (tree / "Cargo.lock").write_bytes(lock)
    if digest(tree / "Cargo.lock") != crates["cargoLockSha256"]:
        raise ValueError("Preserved Cargo lock checksum mismatch")
    report = json.loads((sources / "openssl-vector-moves.json").read_text())
    if not report["passed"] or report["alignedVectorMemoryMoves"] != 0 or report["unaligned512MemoryMoves"] <= 0:
        raise ValueError("Original OpenSSL instruction check did not pass")
    sdks = list((work / "build").glob("mpv-dev-x86_64-*-git-*"))
    if len(sdks) != 1:
        raise ValueError("Expected exactly one preserved SDK")
    dll = sdks[0] / "libmpv-2.dll"
    original_hash = digest(dll)
    evidence = json.loads((root / ".cache/libmpv-recovery-provenance.json").read_text())
    evidence["dllSha256"] = original_hash
    (sources / "packaging-recovery.json").write_text(json.dumps(evidence, indent=2) + "\n")
    # Only PE metadata is read during packaging. No compiler or linker is run.
    objdump = shutil.which("objdump")
    if not objdump:
        raise ValueError("Host objdump is unavailable")
    tools = work / "build/install/bin"
    tools.mkdir(parents=True, exist_ok=True)
    (tools / "cross-objdump").symlink_to(objdump)
    # Reconstruct conservative source-closure roots from every captured project.
    projects = sources / "projects"
    for receipt in sources.glob("*.json"):
        record = json.loads(receipt.read_text())
        if "archive" in record and "name" in record and (projects / (record["name"] + ".json")).is_file():
            (work / "build" / (record["name"] + "-download")).touch()
    (root / "dist/libmpv-own-d3d11-refresh").mkdir(parents=True, exist_ok=True)
    package(work, root, "d3d11-refresh")
    if digest(dll) != original_hash:
        raise ValueError("Packaging changed the compiled DLL")
    print("Recovered and packaged unchanged DLL " + original_hash)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify", action="store_true")
    parser.add_argument("--package", action="store_true")
    parser.add_argument("--run")
    args = parser.parse_args()
    if args.verify:
        verify(args.run)
    elif args.package:
        recover()
    else:
        parser.error("Choose --verify or --package")
