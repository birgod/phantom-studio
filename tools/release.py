#!/usr/bin/env python3
"""Makes a version: writes it into CMakeLists.txt, commits, and tags.

    tools/release.py 0.2.0          v0.2.0
    tools/release.py 0.2.0-rc.1     v0.2.0-rc.1, a prerelease of 0.2.0

CMakeLists.txt is the one place the version is written; the part after the
dash goes only into the tag, and CI hands it to the build (PH_VERSION_SUFFIX).
Pushing the tag (git push origin v0.2.0) is what starts the release build
(.github/workflows/release.yml), and is left to whoever runs this.
"""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROJECT = re.compile(r"^(project\(PhantomStudio VERSION )([0-9.]+)( )", re.M)


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args], cwd=ROOT, capture_output=True, text=True, check=True
    ).stdout.strip()


def main() -> int:
    if len(sys.argv) != 2 or not re.fullmatch(
        r"[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?", sys.argv[1]
    ):
        print(__doc__, file=sys.stderr)
        return 64
    version = sys.argv[1]
    number = version.split("-")[0]
    tag = f"v{version}"

    if git("status", "--porcelain", "--untracked-files=no"):
        print("Commit or stash what is changed first.", file=sys.stderr)
        return 1
    if git("tag", "--list", tag):
        print(f"{tag} exists already.", file=sys.stderr)
        return 1

    cmake = ROOT / "CMakeLists.txt"
    text = cmake.read_text()
    match = PROJECT.search(text)
    if not match:
        print("No project(PhantomStudio VERSION ...) in CMakeLists.txt", file=sys.stderr)
        return 1
    if match.group(2) != number:
        cmake.write_text(PROJECT.sub(rf"\g<1>{number}\g<3>", text, count=1))
        git("commit", "--quiet", "-m", f"chore(release): {number}", "--", "CMakeLists.txt")
    git("tag", "--annotate", tag, "-m", f"Phantom Studio {version}")
    print(f"Tagged {tag}. Start the release build with: git push origin HEAD {tag}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
