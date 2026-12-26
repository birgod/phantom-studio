#!/usr/bin/env python3
"""Checks a change the way CI does, against the commit it starts from.

    tools/ci/lint.py <base commit>    (for main, tools/ci/passed.py says which)

- C++ formatting, on the lines the change touches only: older code that was
  never formatted does not fail the change that happens to sit next to it.
  Not Objective-C, which .clang-format does not cover.
- No file over 1 MiB added (CONTRIBUTING.md: large files are linked, not kept).
- No comment pointing at documents that are not committed (polish/, agents/):
  whoever reads the code cannot open them.
- No asset type with an icon the editor does not have: it is shown without one,
  and only the log says so.

Exits 1 when anything fails, after reporting everything.
"""

import re
import shutil
import subprocess
import sys

FORMATTED_SUFFIXES = (".c", ".cc", ".cpp", ".h", ".hpp")
SOURCE_SUFFIXES = (*FORMATTED_SUFFIXES, ".m", ".mm")
MAX_ADDED_BYTES = 1024 * 1024
UNCOMMITTED_DOCUMENT = re.compile(r"\b(polish/|agents/[\w-]+\.md)")
ASSET_ICON = re.compile(r'^HEAD:([^:]+:\d+):.*\bAssetIcon,\s*"([^"]+)"')


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args], check=True, capture_output=True, text=True
    ).stdout


def is_vendored(path: str) -> bool:
    # Conan recipes carry upstream's files as they are, and any byte changed
    # in one changes the recipe's revision, rebuilding what depends on it.
    return any(
        path.startswith(f"{root}/") or f"/{root}/" in path
        for root in ("3rdparty", "conan")
    )


def changed_files(base: str, status: str) -> list[str]:
    out = git("diff", "--name-only", f"--diff-filter={status}", base, "HEAD")
    return [path for path in out.splitlines() if not is_vendored(path)]


def check_format(base: str) -> list[str]:
    files = [f for f in changed_files(base, "ACMR") if f.endswith(FORMATTED_SUFFIXES)]
    if not files:
        return []
    tool = shutil.which("git-clang-format")
    if tool is None:
        return ["git-clang-format is not on PATH (pip install -r tools/ci/requirements.txt)"]
    result = subprocess.run(
        [tool, "--diff", base, "HEAD", "--", *files], capture_output=True, text=True
    )
    if "diff --git" not in result.stdout:
        # One file it cannot read, and it has looked at none.
        return [f"git-clang-format: {result.stderr.strip()}"] if result.returncode else []
    print(result.stdout)
    return ["clang-format would change the lines above (run `git clang-format " + base + "`)"]


def check_large_files(base: str) -> list[str]:
    errors = []
    for path in changed_files(base, "A"):
        size = int(git("cat-file", "-s", f"HEAD:{path}"))
        if size > MAX_ADDED_BYTES:
            errors.append(f"{path}: {size / 1048576:.1f} MiB added (limit 1 MiB)")
    return errors


def check_comments(base: str) -> list[str]:
    errors = []
    files = [f for f in changed_files(base, "ACMR") if f.endswith(SOURCE_SUFFIXES)]
    if not files:
        return []
    diff = git("diff", "-U0", base, "HEAD", "--", *files)
    path, line = "", 0
    for text in diff.splitlines():
        if text.startswith("+++ "):
            path = text[6:]
        elif text.startswith("@@"):
            line = int(re.search(r"\+(\d+)", text).group(1))
        elif text.startswith("+"):
            if UNCOMMITTED_DOCUMENT.search(text):
                errors.append(f"{path}:{line}: refers to a document that is not committed")
            line += 1
    return errors


def check_icons(base: str) -> list[str]:
    icons = "editor/src/icons"
    bundled = git("ls-tree", "--name-only", "HEAD", f"{icons}/").split()
    # Said by types of plugins as well, which no test has all of.
    said = git("grep", "-n", "PhMeta::AssetIcon,", "HEAD", "--", "engine", "plugins", "editor")
    errors = []
    for text in said.splitlines():
        found = ASSET_ICON.match(text)
        if found and f"{icons}/{found[2]}.svg" not in bundled:
            errors.append(
                f"{found[1]}: no icon '{found[2]}' (run `python tools/icon/add.py {found[2]}`)"
            )
    return errors


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    base = sys.argv[1]
    # A push that creates a branch has no "before"; compare with the parent.
    if set(base) <= {"0"} or subprocess.run(
        ["git", "cat-file", "-e", f"{base}^{{commit}}"], capture_output=True
    ).returncode:
        base = "HEAD~1"
    base = git("merge-base", base, "HEAD").strip()

    failed = False
    for name, check in (
        ("format", check_format),
        ("large files", check_large_files),
        ("comments", check_comments),
        ("icons", check_icons),
    ):
        errors = check(base)
        print(f"{name}: {'ok' if not errors else 'FAILED'}")
        for error in errors:
            print(f"  {error}")
        failed |= bool(errors)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
