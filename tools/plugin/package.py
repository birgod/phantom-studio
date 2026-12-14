#!/usr/bin/env python3
"""Package a built plugin bundle as a .phplugin archive.

A .phplugin is the bundle directory zipped, nothing more: the layout that runs
from <plugins>/<Id>/ is the layout that ships, so installing is extracting into
one of the plugin search roots.

    tools/plugin/package.py build/bin/plugins/Mujoco -o dist/

Produces dist/Mujoco-0.3.1-linux-x64.phplugin, or Mujoco-0.3.1.phplugin when
the bundle carries binaries for more than one platform.
"""

import argparse
import sys
import tomllib
import zipfile
from pathlib import Path


def platform_suffix(manifest: dict) -> str:
    platforms = sorted(
        entry["platform"]
        for entry in manifest.get("library", [])
        if "platform" in entry
    )
    # Several platforms in one bundle is the real distribution shape, and there
    # is no single tag for it.
    return f"-{platforms[0]}" if len(platforms) == 1 else ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path, help="the plugin bundle directory")
    parser.add_argument(
        "-o", "--out", type=Path, default=Path("."), help="output directory"
    )
    args = parser.parse_args()

    manifest_path = args.bundle / "plugin.toml"
    if not manifest_path.is_file():
        print(f"{args.bundle}: no plugin.toml -- not a bundle", file=sys.stderr)
        return 1

    with manifest_path.open("rb") as handle:
        manifest = tomllib.load(handle)

    plugin = manifest.get("plugin", {})
    plugin_id = plugin.get("id")
    if not plugin_id:
        print(f"{manifest_path}: plugin.id is missing", file=sys.stderr)
        return 1
    version = plugin.get("version", "0.0.0")

    # Built and tested, never handed out: a plugin that carries an SDK whose
    # terms forbid shipping it (Canon's EDSDK).
    if manifest.get("build", {}).get("dist", True) is False:
        print(f"{plugin_id}: not packaged ([build] dist = false)")
        return 0

    args.out.mkdir(parents=True, exist_ok=True)
    archive = args.out / f"{plugin_id}-{version}{platform_suffix(manifest)}.phplugin"

    # Paths are stored under <Id>/ so extracting into a search root lands the
    # bundle where the loader looks for it.
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zip_file:
        for path in sorted(args.bundle.rglob("*")):
            if path.is_file():
                zip_file.write(path, Path(plugin_id) / path.relative_to(args.bundle))

    print(archive)
    return 0


if __name__ == "__main__":
    sys.exit(main())
