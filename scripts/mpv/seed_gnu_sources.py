"""Use byte-identical HTTPS mirrors for locked GNU inputs before CMake downloads."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from urllib.parse import urlsplit

from preflight_sources import load_lock


def seed(work, pins, transfer=None):
    if transfer is None:
        def transfer(url, destination):
            subprocess.run(["curl", "--fail", "--location", "--proto", "=https", "--proto-redir", "=https",
                            "--connect-timeout", "15", "--max-time", "180", "--retry", "1",
                            "--retry-all-errors", "--retry-max-time", "240", url, "-o", str(destination)],
                           check=True, timeout=300)
    records = []
    for name, pin in pins.items():
        url = pin.get("url", "")
        parsed = urlsplit(url)
        if parsed.netloc != "ftp.gnu.org":
            continue
        if parsed.scheme != "https" or not re.fullmatch(r"[a-z0-9-]+", name):
            raise ValueError("Unexpected GNU source identity")
        relative = parsed.path.removeprefix("/pub").removeprefix("/gnu/")
        if relative == parsed.path or ".." in relative.split("/"):
            raise ValueError("Unexpected GNU archive path")
        algorithm, expected = pin["urlHash"].split("=", 1)
        if algorithm not in ("SHA256", "SHA512"):
            raise ValueError("GNU archive requires its pinned SHA-256 or SHA-512")
        directory = work / "trees" / name
        directory.mkdir(parents=True, exist_ok=True)
        archive = directory / Path(relative).name
        receipt = work / "sources/downloads" / (name + ".json")
        if archive.exists() or receipt.exists():
            raise FileExistsError("Refusing to replace a GNU source download")
        temporary = archive.with_suffix(archive.suffix + ".partial")
        errors = []
        for actual in ("https://mirrors.kernel.org/gnu/" + relative,
                       "https://ftpmirror.gnu.org/" + relative, url):
            try:
                transfer(actual, temporary)
                with temporary.open("rb") as stream:
                    observed = hashlib.file_digest(stream, algorithm.lower()).hexdigest()
                if observed != expected.lower():
                    raise ValueError("GNU source archive checksum mismatch")
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                temporary.unlink(missing_ok=True)
                errors.append(str(error))
                continue
            temporary.replace(archive)
            record = {"origin": url, "downloadUrl": actual, "urlHash": pin["urlHash"],
                      "size": archive.stat().st_size}
            receipt.parent.mkdir(parents=True, exist_ok=True)
            receipt.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
            records.append(record)
            print(f"Verified {name}: {actual}; {pin['urlHash']}", flush=True)
            break
        else:
            raise ValueError(f"No verified GNU input {name}: {errors}")
    return records


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--lock", type=Path, required=True)
    args = parser.parse_args()
    seed(args.work.resolve(), load_lock(args.lock))
