# Branding

Application identity assets: the logo, every icon derived from it, and the
per-platform files the OS needs. Editor icons are a different thing entirely —
those are the tree-shaken Tabler set in `editor/src/icons/`, see
[tools/icon/README.md](../icon/README.md).

`branding/logo.svg` is the only hand-edited file. Everything else is generated
and committed, so building Phantom Studio needs no image tooling at all — only
this script does, and only Inkscape:

```sh
python tools/branding/generate.py
```

The `.ico` and `.icns` containers are written directly rather than through
ImageMagick, which writes uncompressed BMP entries into ICO (10x the size) and
only the first frame into ICNS (a 16x16-only bundle icon).

## Artifacts

| Path | Role |
|------|------|
| `branding/logo.svg` | Master (Inkscape). Edit this one. |
| `branding/icon.svg` | Plain-SVG export, scaffolding layers dropped. Bundled in the editor. |
| `branding/icon-small.svg` | Pixel blocks removed and the mark scaled to fill the frame. They read as noise below 48px. |
| `branding/icons/icon-*.png` | 16–1024. Below 48 comes from `icon-small.svg`. Bundled in the editor for `QIcon`. |
| `branding/favicon.ico` | For a future docs site / GitHub Pages. |
| `branding/social-preview.png` | 1280×640 GitHub card — **upload manually**, see below. |
| `branding/dist/linux/phantomstudio.desktop` | Desktop entry. Its basename drives the Wayland window icon. |
| `branding/dist/windows/{icon.ico,Program.rc.in}` | Executable icon and version, compiled into `PhantomStudio.exe` and `PhantomRuntime.exe`. |
| `branding/dist/macos/icon.icns` | Bundle icon (art inset to 82%, per the macOS free-form convention). |
| `branding/dist/macos/Info.plist.in` | What the bundle says of itself: name, identifier, icon, version. Filled in by `cmake/PhMacBundle.cmake`. |

## Where it is consumed

- **Editor window icon** — `PhBranding::appIcon()` builds a multi-size `QIcon`
  from the qrc bundle; `studio/src/main.cpp` passes it to `setWindowIcon()`.
- **Wayland** ignores `setWindowIcon()`. The icon comes from the desktop entry,
  matched by `QGuiApplication::setDesktopFileName("phantomstudio")`. Keep that
  string, the `.desktop` basename, and the installed
  `share/icons/hicolor/<size>/apps/phantomstudio.png` names in sync.
- **QML** — `qrc:/branding/icon.svg` (welcome page). Not routed through
  `image://phicon/`: that provider tints single-color Tabler strokes, which is
  the wrong model for a multi-color mark.
- **Standalone SDL windows** — `PhWindow::setIcon(const PhImage&)`, fed from
  `icons/icon-256.png`. Not yet wired; the editor's main window is Qt-owned so
  it never takes this path.

## GitHub

Nothing in a repository is picked up automatically. What actually works:

1. **Social preview card** — Settings → Social preview → upload
   `branding/social-preview.png`. One-time, and again whenever the logo changes.
2. **README logo** — an `<img>` tag with a relative path (markdown image syntax
   cannot set a width).
3. **Owner avatar** — the round icon beside the repository name is a user /
   organization profile setting, not a repository file. Use `icons/icon-512.png`.
