#!/usr/bin/env python3
"""Generate every branding artifact from branding/logo.svg.

Outputs are committed so building Phantom Studio never requires Inkscape or
ImageMagick; only this script does. Run it after editing the master logo:

    python tools/branding/generate.py

See tools/branding/README.md for what each artifact is used for.
"""

from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

SVG_NS = "http://www.w3.org/2000/svg"
INK_NS = "{http://www.inkscape.org/namespaces/inkscape}"

ROOT = Path(__file__).resolve().parents[2]
BRANDING = ROOT / "branding"
MASTER = BRANDING / "logo.svg"

# Sizes below this lose the pixel blocks and use the simplified mark.
SMALL_THRESHOLD = 48

# Empty border kept around the artwork. Window and task bar icons are drawn in
# a cell the environment already pads, so this stays tight.
ICON_MARGIN = 0.02
PNG_SIZES = [16, 24, 32, 48, 64, 128, 256, 512, 1024]
FAVICON_SIZES = [16, 24, 32, 48]
WIN_ICO_SIZES = [16, 24, 32, 48, 64, 128, 256]
# icns chunk types per pixel size. The ic1x codes are the @2x variants of the
# next size down, so one rendering serves both lookups.
ICNS_TYPES = {
    16: [b"icp4"],
    32: [b"icp5", b"ic11"],
    64: [b"icp6", b"ic12"],
    128: [b"ic07"],
    256: [b"ic08", b"ic13"],
    512: [b"ic09", b"ic14"],
    1024: [b"ic10"],
}

# Art inset inside the icns canvas, per the macOS free-form icon convention.
ICNS_INSET = 0.82

# Matches color.welcome.background in editor/themes/dark.toml.
SOCIAL_BACKGROUND = "#1a1a2e"
SOCIAL_SIZE = (1280, 640)


def run(args: list[str]) -> str:
    result = subprocess.run(args, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"command failed: {' '.join(args)}\n{result.stderr}")
    return result.stdout


def require_tools() -> str:
    inkscape = shutil.which("inkscape")
    if not inkscape:
        sys.exit("inkscape not found (the only external tool this script needs)")
    return inkscape


def load_master() -> ET.ElementTree:
    ET.register_namespace("", SVG_NS)
    if not MASTER.exists():
        sys.exit(f"master logo not found: {MASTER}")
    return ET.parse(MASTER)


def strip_hidden_layers(root: ET.Element) -> None:
    """Drop Inkscape scaffolding layers (Base / Guide are display:none)."""
    for parent in root.iter():
        for child in list(parent):
            if "display:none" in (child.get("style") or ""):
                parent.remove(child)


def remove_layer(root: ET.Element, label: str) -> None:
    for parent in root.iter():
        for child in list(parent):
            if child.get(INK_NS + "label") == label:
                parent.remove(child)


def export_plain(tree: ET.ElementTree, inkscape: str, out: Path) -> None:
    """Write `tree` through Inkscape's plain-SVG export (drops editor metadata)."""
    tmp = out.with_suffix(".tmp.svg")
    tree.write(tmp, xml_declaration=True, encoding="UTF-8")
    run([inkscape, str(tmp), "--export-plain-svg", "--export-filename", str(out)])
    tmp.unlink()


def drawing_bounds(inkscape: str, path: Path) -> tuple[float, float, float, float]:
    out = run(
        [
            inkscape,
            "--query-x",
            "--query-y",
            "--query-width",
            "--query-height",
            str(path),
        ]
    )
    return tuple(float(v) for v in out.split())  # type: ignore[return-value]


def fit_scale(bounds: tuple[float, float, float, float], canvas: float,
              margin: float) -> float:
    return canvas * (1.0 - 2.0 * margin) / max(bounds[2], bounds[3])


def refit(tree: ET.ElementTree, bounds: tuple[float, float, float, float],
          canvas: float, scale: float) -> None:
    """Re-center the drawing on the canvas at `scale`.

    Both variants are placed at the same scale, so the mark is exactly the same
    size whichever one a given icon size pulls from. Fitting each to its own
    bounds instead would render the blocks-less variant ~18% larger, which is
    visible when the title bar takes a small size and the task bar a large one.
    """
    x, y, w, h = bounds
    tx = canvas / 2.0 - scale * (x + w / 2.0)
    ty = canvas / 2.0 - scale * (y + h / 2.0)

    root = tree.getroot()
    group = ET.Element(
        f"{{{SVG_NS}}}g",
        {"transform": f"translate({tx:.4f},{ty:.4f}) scale({scale:.6f})"},
    )
    for child in list(root):
        if child.tag == f"{{{SVG_NS}}}defs":
            continue
        root.remove(child)
        group.append(child)
    root.append(group)


def render_png(inkscape: str, src: Path, size: int, out: Path) -> None:
    run([inkscape, "-w", str(size), "-h", str(size), str(src),
         "-o", str(out), "--export-background-opacity", "0"])


def write_social_preview(inkscape: str, out: Path) -> None:
    """Compose the GitHub card as SVG, then rasterize.

    Text goes through Inkscape rather than ImageMagick's -annotate: font names
    resolve via fontconfig, so "sans-serif" works on any machine.
    """
    width, height = SOCIAL_SIZE
    # Written next to the icons so the <image> href resolves relatively.
    source = out.with_name(".social-preview.svg")
    source.write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" '
        f'xmlns:xlink="http://www.w3.org/1999/xlink" '
        f'width="{width}" height="{height}" viewBox="0 0 {width} {height}">'
        f'<rect width="{width}" height="{height}" fill="{SOCIAL_BACKGROUND}"/>'
        f'<image xlink:href="icons/icon-512.png" x="140" y="64" '
        f'width="512" height="512"/>'
        f'<g font-family="sans-serif" fill="#f0f0f5">'
        f'<text x="676" y="300" font-size="104" font-weight="600">Phantom</text>'
        f'<text x="676" y="412" font-size="104" font-weight="600">Studio</text>'
        f'<text x="680" y="474" font-size="30" fill="#8a8aa0">'
        f'3D / 2D / Node Graph platform</text>'
        f"</g></svg>",
        encoding="utf-8",
    )
    run([inkscape, "-w", str(width), "-h", str(height), str(source), "-o", str(out)])
    source.unlink()


def write_ico(pngs: list[tuple[int, bytes]], out: Path) -> None:
    """Pack PNG-payload icon entries (Vista+ reads PNG at every size).

    ImageMagick writes uncompressed BMP entries instead, which costs ~10x for
    the 256px entry alone.
    """
    header = struct.pack("<HHH", 0, 1, len(pngs))
    offset = len(header) + 16 * len(pngs)
    entries, payloads = b"", b""
    for size, data in pngs:
        dim = 0 if size >= 256 else size  # 0 means 256 in the ICO header
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32,
                               len(data), offset)
        payloads += data
        offset += len(data)
    out.write_bytes(header + entries + payloads)


def write_icns(pngs: list[tuple[bytes, bytes]], out: Path) -> None:
    """Pack an icns container: 'icns' + length, then type/length/PNG chunks.

    ImageMagick's ICNS writer only emits the first frame, so the bundle icon
    ends up 16x16 only.
    """
    body = b"".join(
        code + struct.pack(">I", len(data) + 8) + data for code, data in pngs
    )
    out.write_bytes(b"icns" + struct.pack(">I", len(body) + 8) + body)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()

    inkscape = require_tools()
    icons = BRANDING / "icons"
    dist = BRANDING / "dist"
    icons.mkdir(parents=True, exist_ok=True)
    for platform in ("linux", "windows", "macos"):
        (dist / platform).mkdir(parents=True, exist_ok=True)

    # icon.svg: the master without Inkscape scaffolding, refit to the canvas.
    # The master leaves ~17% empty around the drawing, which reads as a small
    # icon in a task bar next to icons that fill their cell.
    full = load_master()
    strip_hidden_layers(full.getroot())
    icon_svg = BRANDING / "icon.svg"
    export_plain(full, inkscape, icon_svg)
    scale = fit_scale(drawing_bounds(inkscape, icon_svg), 1024.0, ICON_MARGIN)
    refit(full, drawing_bounds(inkscape, icon_svg), canvas=1024.0, scale=scale)
    export_plain(full, inkscape, icon_svg)

    # icon-small.svg: pixel blocks removed. They read as noise below 48px and
    # only cost the mark its silhouette. Same scale as icon.svg, so the ring
    # does not change size when an icon size crosses SMALL_THRESHOLD.
    small = load_master()
    strip_hidden_layers(small.getroot())
    remove_layer(small.getroot(), "Blocks")
    small_svg = BRANDING / "icon-small.svg"
    export_plain(small, inkscape, small_svg)
    refit(small, drawing_bounds(inkscape, small_svg), canvas=1024.0, scale=scale)
    export_plain(small, inkscape, small_svg)

    for size in PNG_SIZES:
        src = small_svg if size < SMALL_THRESHOLD else icon_svg
        render_png(inkscape, src, size, icons / f"icon-{size}.png")
        print(f"icons/icon-{size}.png")

    def png(size: int) -> bytes:
        return (icons / f"icon-{size}.png").read_bytes()

    write_ico([(s, png(s)) for s in FAVICON_SIZES], BRANDING / "favicon.ico")
    write_ico([(s, png(s)) for s in WIN_ICO_SIZES], dist / "windows" / "icon.ico")

    # macOS free-form icons sit inset in their canvas rather than bleeding to
    # the edge, so the .icns art is rendered smaller inside the same square.
    macos_svg = BRANDING / ".icon-macos.svg"
    macos = load_master()
    strip_hidden_layers(macos.getroot())
    export_plain(macos, inkscape, macos_svg)
    macos_bounds = drawing_bounds(inkscape, macos_svg)
    refit(macos, macos_bounds, canvas=1024.0,
          scale=fit_scale(macos_bounds, 1024.0, (1.0 - ICNS_INSET) / 2.0))
    export_plain(macos, inkscape, macos_svg)

    icns_dir = BRANDING / ".icns"
    icns_dir.mkdir(exist_ok=True)
    icns_entries = []
    for size, codes in ICNS_TYPES.items():
        frame = icns_dir / f"{size}.png"
        render_png(inkscape, macos_svg, size, frame)
        data = frame.read_bytes()
        icns_entries += [(code, data) for code in codes]
    write_icns(icns_entries, dist / "macos" / "icon.icns")
    shutil.rmtree(icns_dir)
    macos_svg.unlink()

    write_social_preview(inkscape, BRANDING / "social-preview.png")

    print("favicon.ico, social-preview.png, dist/windows/icon.ico, dist/macos/icon.icns")


if __name__ == "__main__":
    main()
