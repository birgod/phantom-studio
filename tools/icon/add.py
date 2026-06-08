#!/usr/bin/env python3
"""Bundle Tabler icons into the editor (the tree-shaken, shipped set).

Copies the chosen SVGs from the dev cache into editor/resources/icons/tabler/.
CMake re-globs that directory on the next configure, so no qrc editing is needed.
Usage: python tools/icon/add.py <name>..."""
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CACHE = ROOT / ".cache" / "tabler-icons"
OUTLINE = CACHE / "icons" / "outline"
BUNDLE = ROOT / "editor" / "src" / "icons"
INDEX = HERE / "index.json"


def resolve_alias(name):
    if INDEX.is_file():
        aliases = json.loads(INDEX.read_text()).get("aliases", {})
        if name in aliases:
            print(f".. '{name}' is an alias -> '{aliases[name]}'")
            return aliases[name]
    return name


def main():
    names = sys.argv[1:]
    if not names:
        sys.exit("usage: python tools/icon/add.py <icon-name>...")

    if not OUTLINE.is_dir():
        subprocess.run([sys.executable, str(HERE / "sync.py")], check=True)
    BUNDLE.mkdir(parents=True, exist_ok=True)

    for raw in names:
        name = resolve_alias(raw)
        src = OUTLINE / f"{name}.svg"
        if not src.is_file():
            print(f"!! not found: {name} (try: python tools/icon/find.py {name})")
            continue
        dst = BUNDLE / f"{name}.svg"
        if dst.is_file():
            print(f"== already bundled: {name}")
            continue
        shutil.copyfile(src, dst)
        print(f"++ bundled: {name}")


if __name__ == "__main__":
    main()
