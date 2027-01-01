"""Donor patch preflight must catch stale patches without altering sources."""

from pathlib import Path
import tempfile
import unittest

from check_recipe_patches import check, git


class RecipePatchTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="lampaua-recipe-patches-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / "source"
        self.source.mkdir()
        git(self.source, "init", "--quiet")
        git(self.source, "config", "user.name", "Fixture")
        git(self.source, "config", "user.email", "fixture@example.invalid")
        self.file = self.source / "meson.build"
        self.file.write_text("old\n")
        git(self.source, "add", ".")
        git(self.source, "commit", "--quiet", "-m", "original")
        self.original = git(self.source, "rev-parse", "HEAD")
        self.file.write_text("new\n")
        git(self.source, "commit", "--quiet", "-am", "patch")
        self.upstream = git(self.source, "rev-parse", "HEAD")
        patch = git(self.source, "format-patch", "-1", "--stdout")
        git(self.source, "checkout", "--detach", self.original)
        self.recipes = self.root / "recipes"
        self.packages = self.recipes / "packages"
        self.packages.mkdir(parents=True)
        self.recipe = self.packages / "example.cmake"
        self.recipe.write_text('PATCH_COMMAND ${EXEC} git am --3way ${CMAKE_CURRENT_SOURCE_DIR}/example-*.patch\n')
        (self.packages / "example-0001.patch").write_text(patch + "\n")
        self.projects = {"example": {"source": str(self.source), "repository": "https://example.invalid/repo", "revision": self.original}}

    def test_valid_series_preserves_source_files_head_and_index(self):
        index = (self.source / ".git/index").read_bytes()
        self.assertEqual(check(self.recipes, self.projects, {}), ["example"])
        self.assertEqual(self.file.read_text(), "old\n")
        self.assertEqual(git(self.source, "rev-parse", "HEAD"), self.original)
        self.assertEqual((self.source / ".git/index").read_bytes(), index)

    def test_already_integrated_patch_fails_before_compilation(self):
        git(self.source, "checkout", "--detach", self.upstream)
        with self.assertRaisesRegex(ValueError, "Recipe patch validation failed"):
            check(self.recipes, self.projects, {})
        self.assertEqual(self.file.read_text(), "new\n")
        self.assertEqual(git(self.source, "status", "--porcelain"), "")

    def test_missing_patch_is_rejected(self):
        (self.packages / "example-0001.patch").unlink()
        with self.assertRaisesRegex(ValueError, "Missing donor patch"):
            check(self.recipes, self.projects, {})

    def test_removed_libdvdnav_patch_requires_ancestor_and_removed_flag(self):
        self.recipe.rename(self.packages / "libdvdnav.cmake")
        (self.packages / "libdvdnav.cmake").write_text('ExternalProject_Add(libdvdnav)\n')
        project = {**self.projects["example"], "revision": self.upstream}
        config = {"libdvdnavUpstreamedPatch": self.upstream}
        with self.assertRaises(ValueError):
            check(self.recipes, {"libdvdnav": project}, {"libdvdnavUpstreamedPatch": "f" * 40})
        git(self.source, "checkout", "--detach", self.upstream)
        self.assertEqual(check(self.recipes, {"libdvdnav": project}, config), [])
        self.file.write_text("'-mno-ms-bitfields'\n")
        with self.assertRaisesRegex(ValueError, "still contains"):
            check(self.recipes, {"libdvdnav": project}, config)


if __name__ == "__main__":
    unittest.main()
