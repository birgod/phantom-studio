#!/usr/bin/env python3
"""Build the committed search index from the cached Tabler SVGs.

Each Tabler SVG embeds `category` and `tags` in a leading XML comment; we parse
those into a compact index.json (metadata only, no SVG bodies) so find.py works
offline without the multi-megabyte cache."""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CACHE = ROOT / ".cache" / "tabler-icons"
OUTLINE = CACHE / "icons" / "outline"
INDEX = HERE / "index.json"
VERSION = "v3.9.0"

CAT_RE = re.compile(r"category:\s*(.+)")
TAGS_RE = re.compile(r"tags:\s*\[(.*?)\]", re.S)


def parse(head):
    cat = ""
    tags = []
    if m := CAT_RE.search(head):
        cat = m.group(1).strip()
    if m := TAGS_RE.search(head):
        tags = [t.strip().strip("\"'") for t in m.group(1).split(",") if t.strip()]
    return cat, tags


def main():
    if not OUTLINE.is_dir():
        sys.exit("cache missing; run: python tools/icon/sync.py")

    icons = []
    for svg in sorted(OUTLINE.glob("*.svg")):
        cat, tags = parse(svg.read_text(encoding="utf-8")[:600])
        icons.append({"name": svg.stem, "category": cat, "tags": tags})

    aliases = {}
    af = CACHE / "aliases.json"
    if af.is_file():
        aliases = json.loads(af.read_text()).get("outline", {})

    data = {"version": VERSION, "count": len(icons),
            "icons": icons, "aliases": aliases}
    INDEX.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")))
    print(f"wrote {INDEX} ({len(icons)} icons, {len(aliases)} aliases)")


if __name__ == "__main__":
    main()
