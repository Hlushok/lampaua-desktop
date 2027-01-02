"""Verify the rebuilt Win64 OpenSSL object uses unaligned SIMD memory moves."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile


def verify(archive, prefix, output):
    members = subprocess.check_output([prefix + "ar", "t", str(archive)], text=True).splitlines()
    matches = [name for name in members if re.search(r"(?:^|-)aes_vaes512_intrinsics\.(?:o|obj)$", name)]
    if len(matches) != 1:
        raise ValueError("Expected exactly one VAES512 intrinsics object")
    member = matches[0]
    with tempfile.TemporaryDirectory(prefix="lampaua-openssl-vectors-") as directory:
        obj = Path(directory) / "vectors.o"
        obj.write_bytes(subprocess.check_output([prefix + "ar", "p", str(archive), member]))
        assembly = subprocess.check_output([prefix + "objdump", "-d", "--no-show-raw-insn", str(obj)], text=True)
    instructions = []
    for line in assembly.splitlines():
        match = re.match(r"\s*[0-9a-f]+:\s+([a-z0-9]+)\s+(.*)", line)
        if match:
            instructions.append(match.groups())
    aligned = [(op, args) for op, args in instructions
               if re.fullmatch(r"v?mov(dqa(32|64)?|ap[sd])", op) and "(" in args]
    if aligned:
        raise ValueError(f"Aligned vector memory moves remain: {aligned[:8]}")
    unaligned = sum(op == "vmovdqu64" and "%zmm" in args and "(" in args
                    for op, args in instructions)
    if unaligned == 0:
        raise ValueError("No AVX-512 unaligned memory moves found; wrong/empty object")
    report = {"passed": True, "member": member,
              "alignedVectorMemoryMoves": len(aligned),
              "unaligned512MemoryMoves": unaligned,
              "scope": "Static instruction check; Ryzen runtime acceptance is separate"}
    output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--prefix", default="x86_64-w64-mingw32-")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    verify(args.archive, args.prefix, args.output)
