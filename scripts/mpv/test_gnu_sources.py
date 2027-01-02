"""Source mirrors must preserve pinned content and original provenance."""

import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from seed_gnu_sources import seed


class GnuSourceTests(unittest.TestCase):
    def test_verified_mirror_is_cached_under_original_filename(self):
        data = b"original GNU archive bytes"
        origin = "https://ftp.gnu.org/gnu/gcc/gcc-test/gcc-test.tar.xz"
        pin = {"url": origin, "urlHash": "SHA512=" + hashlib.sha512(data).hexdigest()}
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            calls = []
            def transfer(url, target):
                calls.append(url)
                target.write_bytes(data)
            records = seed(work, {"gcc": pin}, transfer)
            self.assertEqual(calls, ["https://mirrors.kernel.org/gnu/gcc/gcc-test/gcc-test.tar.xz"])
            self.assertEqual((work / "trees/gcc/gcc-test.tar.xz").read_bytes(), data)
            self.assertEqual(records[0]["origin"], origin)
            self.assertEqual(json.loads((work / "sources/downloads/gcc.json").read_text()), records[0])
            with self.assertRaises(FileExistsError):
                seed(work, {"gcc": pin}, transfer)

    def test_mismatched_mirror_never_becomes_cached_source(self):
        data = b"accepted"
        pin = {"url": "https://ftp.gnu.org/pub/gnu/libiconv/libiconv-test.tar.gz",
               "urlHash": "SHA256=" + hashlib.sha256(data).hexdigest()}
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            def transfer(url, target):
                target.write_bytes(b"wrong")
            with self.assertRaisesRegex(ValueError, "No verified GNU input"):
                seed(work, {"libiconv": pin}, transfer)
            self.assertFalse(list(work.rglob("*.partial")))
            self.assertFalse((work / "trees/libiconv/libiconv-test.tar.gz").exists())


if __name__ == "__main__":
    unittest.main()
