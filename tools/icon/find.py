#!/usr/bin/env python3
"""Search the Tabler icon catalog by intent.

Usage: python tools/icon/find.py <query> [-n N]
Ranks by name / alias / tag / category match and marks icons already bundled."""
import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
INDEX = HERE / "index.json"
BUNDLE = ROOT / "editor" / "src" / "icons"


def score(q, icon, alias_hits):
    name = icon["name"]
    s = 0
    if name == q:
        s += 100
    if q in name.split("-"):
        s += 40
    if name.startswith(q):
        s += 20
    elif q in name:
        s += 10
    for t in icon["tags"]:
        tl = t.lower()
        if tl == q:
            s += 30
        elif q in tl:
            s += 8
    if q in icon.get("category", "").lower():
        s += 5
    s += alias_hits.get(name, 0)
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("query")
    ap.add_argument("-n", type=int, default=15)
    args = ap.parse_args()

    if not INDEX.is_file():
        sys.exit("index.json missing; run: python tools/icon/gen_index.py")
    data = json.loads(INDEX.read_text())
    q = args.query.lower().strip()

    # An alias matching the query boosts its canonical target.
    alias_hits = {}
    for alias, target in data.get("aliases", {}).items():
        if q in alias.lower():
            bonus = 25 if q == alias.lower() else 12
            alias_hits[target] = max(alias_hits.get(target, 0), bonus)

    scored = [(score(q, ic, alias_hits), ic) for ic in data["icons"]]
    scored = [x for x in scored if x[0] > 0]
    scored.sort(key=lambda x: (-x[0], x[1]["name"]))

    bundled = {p.stem for p in BUNDLE.glob("*.svg")} if BUNDLE.is_dir() else set()
    if not scored:
        print(f"no matches for '{q}'")
        return
    for _, ic in scored[: args.n]:
        mark = "*" if ic["name"] in bundled else " "
        tags = ", ".join(ic["tags"][:6])
        print(f"{mark} {ic['name']:<28} [{ic.get('category', '')}] {tags}")
    print("\n(* = already bundled)  add: python tools/icon/add.py <name>")


if __name__ == "__main__":
    main()
