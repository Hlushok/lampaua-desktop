"""Guard the exact OpenSSL recipe workaround for Win64 over-aligned spills."""

from pathlib import Path
import tempfile
import unittest

from prepare_build import enable_openssl_unaligned_moves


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


if __name__ == "__main__":
    unittest.main()
