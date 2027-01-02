"""Guard the exact OpenSSL recipe workaround for Win64 over-aligned spills."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from prepare_build import enable_openssl_unaligned_moves
from verify_openssl_vector_moves import verify


class OpenSSLVectorMovesTests(unittest.TestCase):
    def test_changes_only_compile_flags(self):
        original = ('ExternalProject_Add(openssl\n'
                    '        "CFLAGS=\'-DOSSL_CORE_NAMES_C\'"\n'
                    '        no-shared\n        threads\n)\n')
        with tempfile.TemporaryDirectory() as directory:
            recipe = Path(directory) / "openssl.cmake"
            recipe.write_text(original)
            enable_openssl_unaligned_moves(recipe)
            changed = recipe.read_text()
            self.assertEqual(changed.replace(" -Wa,-muse-unaligned-vector-move", ""), original)

    def test_rejects_changed_recipe_before_building(self):
        with tempfile.TemporaryDirectory() as directory:
            recipe = Path(directory) / "openssl.cmake"
            original = 'CFLAGS="different"\n'
            recipe.write_text(original)
            with self.assertRaises(ValueError):
                enable_openssl_unaligned_moves(recipe)
            self.assertEqual(recipe.read_text(), original)

    def test_win64_obj_member_is_inspected(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "result.json"
            with patch("verify_openssl_vector_moves.subprocess.check_output", side_effect=[
                "other.obj\nlibcrypto-lib-aes_vaes512_intrinsics.obj\n", b"object",
                "   24: vmovdqu64 %zmm0,0x20(%rsp)\n",
            ]) as command:
                verify(Path("libcrypto.a"), "cross-", output)
            self.assertIn("libcrypto-lib-aes_vaes512_intrinsics.obj", command.call_args_list[1].args[0])
            self.assertTrue(output.is_file())

    def test_aligned_spill_fails_acceptance(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "result.json"
            with patch("verify_openssl_vector_moves.subprocess.check_output", side_effect=[
                "libcrypto-lib-aes_vaes512_intrinsics.obj\n", b"object",
                "   24: vmovdqa64 %zmm0,0x20(%rsp)\n   30: vmovdqu64 (%rax),%zmm1\n",
            ]):
                with self.assertRaisesRegex(ValueError, "Aligned vector memory moves remain"):
                    verify(Path("libcrypto.a"), "cross-", output)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
