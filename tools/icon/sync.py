#!/usr/bin/env python3
"""Populate the dev-only Tabler icon cache at a pinned version.

The full icon set (~4.7k SVGs) is fetched here so the LLM can search the whole
catalog at development time. The cache is gitignored; only icons that get
`add.py`-ed are actually bundled into the editor. Idempotent."""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / ".cache" / "tabler-icons"
VERSION = "v3.9.0"
REPO = "https://github.com/tabler/tabler-icons.git"


def main():
    outline = CACHE / "icons" / "outline"
    if outline.is_dir() and "--force" not in sys.argv:
        print(f"cache present: {CACHE} (use --force to refresh)")
        return

    CACHE.parent.mkdir(parents=True, exist_ok=True)
    if not (CACHE / ".git").is_dir():
        subprocess.run(
            ["git", "clone", "--depth", "1", "--branch", VERSION,
             "--filter=blob:none", "--no-checkout", REPO, str(CACHE)],
            check=True,
        )
    subprocess.run(
        ["git", "-C", str(CACHE), "sparse-checkout", "set", "--no-cone",
         "icons/outline", "aliases.json"],
        check=True,
    )
    subprocess.run(["git", "-C", str(CACHE), "checkout", VERSION], check=True)
    print(f"synced {VERSION} -> {CACHE}")


if __name__ == "__main__":
    main()
