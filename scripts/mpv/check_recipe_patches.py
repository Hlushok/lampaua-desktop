"""Check donor Git patch series on disposable indexes before compiling GCC."""

from pathlib import Path
import re
import subprocess
import tempfile


def git(source, *args):
    result = subprocess.run(["git", "-c", "core.autocrlf=false", "-C", str(source), *args],
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise ValueError(f"Recipe patch validation failed: {source.name}: {result.stdout.strip()}")
    return result.stdout.strip()


def check(recipes, projects, config):
    upstreamed = config.get("libdvdnavUpstreamedPatch")
    if upstreamed:
        project = projects["libdvdnav"]
        source = Path(project["source"])
        git(source, "merge-base", "--is-ancestor", upstreamed, project["revision"])
        if "-mno-ms-bitfields" in (source / "meson.build").read_text(encoding="utf-8"):
            raise ValueError("libdvdnav still contains the flag removed by its upstream patch")
    checked = []
    for name, project in sorted(projects.items()):
        if not project.get("repository"):
            continue
        matches = [path for folder in ("packages", "toolchain")
                   for path in (recipes / folder).rglob(f"{name}.cmake")]
        if len(matches) != 1:
            raise ValueError(f"Expected one recipe for patch preflight: {name}")
        recipe = matches[0]
        patterns = re.findall(r'git am --3way \$\{CMAKE_CURRENT_SOURCE_DIR\}/([^\s";]+)',
                              recipe.read_text(encoding="utf-8"))
        if not patterns:
            continue
        if len(patterns) != 1 or not re.fullmatch(r"[A-Za-z0-9_./*+-]+\.patch", patterns[0]) or ".." in patterns[0]:
            raise ValueError(f"Unexpected donor patch command: {name}")
        # CMAKE_CURRENT_SOURCE_DIR is the toolchain/packages directory, even
        # when the recipe itself lives in a subdirectory such as toolchain/llvm.
        folder = recipes / recipe.relative_to(recipes).parts[0]
        patches = sorted(folder.glob(patterns[0]))
        if not patches:
            raise ValueError(f"Missing donor patch files: {name}")
        with tempfile.TemporaryDirectory(prefix=f"lampaua-patches-{name}-") as temporary:
            source = Path(project["source"]).resolve()
            clone = Path(temporary) / name
            git(Path(temporary), "clone", "--shared", "--no-checkout", "--", str(source), str(clone))
            git(clone, "read-tree", "HEAD")
            for patch in patches:
                before = git(clone, "write-tree")
                git(clone, "apply", "--cached", "--3way", "--whitespace=nowarn", str(patch.resolve()))
                if git(clone, "write-tree") == before:
                    raise ValueError(f"Recipe patch validation failed: {name}: already integrated: {patch.name}")
        checked.append(name)
    print(f"Validated donor Git patch series before compilation: {', '.join(checked)}", flush=True)
    return checked
