# Editor Icons (Tabler)

Editor icons come from [Tabler Icons](https://github.com/tabler/tabler-icons)
(MIT). The full catalog is available at **development time** for searching, but
only the icons actually used are **bundled** into the editor (tree-shaking), so
the binary stays small.

Pinned version: **v3.9.0**.

## Workflow

```sh
# 1. (once) fetch the full catalog into the gitignored dev cache (.cache/)
python tools/icon/sync.py

# 2. search the catalog by intent
python tools/icon/find.py save
#   device-floppy   [Devices] save, disk, storage   ...

# 3. bundle the chosen icon (copies the SVG into editor/src/icons/)
python tools/icon/add.py device-floppy
```

Then use it from QML via the `phicon` image provider:

```qml
Image {
    source: "image://phicon/device-floppy?color=%23d0d0d0"  // color is optional
    sourceSize { width: 16; height: 16 }
}
```

In a panel, `PhIcon { name: "device-floppy" }`, or `iconName: "device-floppy"` on
a `PhButton` / `PhToolButton`, writes that URL and takes the color of the theme.

## Two icons in one

Wherever an icon is named, the name may put a small one in a corner of another,
fill it, or strike it through:

```
<icon>[.filled][+<badge>[@tl|tr|bl|br]]

keyframe+plus      a plus at the bottom right, where Tabler puts its own
search+plus@tl     at the top left
keyframe.filled    for what is on
volume+off         struck through
```

Look for one that Tabler draws first (`zoom-in`, `folder-plus`): it reads better
at 16px. Both icons have to be bundled; `PhIconProviderTest` fails on a name in
a panel that is not.

CMake re-globs `editor/src/icons/*.svg` on configure, so adding an
icon needs no qrc edits — just reconfigure/build.

## Files

| File | Role |
|------|------|
| `sync.py`   | Populate the dev cache (`.cache/tabler-icons/`) at the pinned version. |
| `gen_index.py` | Rebuild `index.json` from the cache (run after `sync.py --force` bumps the version). |
| `index.json` | Committed, offline search index (name / category / tags / aliases only). |
| `find.py`   | Search the catalog; `*` marks already-bundled icons. |
| `add.py`    | Copy chosen SVGs from cache into the bundled set (resolves aliases). |

## Notes

- The licence is not kept in the tree. `sync.py` checks Tabler's `LICENSE` out
  into the cache, and `tools/licenses/collect.py` reads it from there at build
  time (running `sync.py` if the cache is missing) to credit the icons in the
  About dialog. A build with no cache needs network once to get it.
- Tabler outline SVGs use `stroke="currentColor"`; the provider tints them via
  `?color=` so icons follow the editor theme.
- Rendering lives in the editor (`PhIconProvider`, QtSvg backend) by design. When
  ThorVG lands in the engine, only the backend swaps — the `image://phicon/<name>`
  API and this tooling stay the same.
