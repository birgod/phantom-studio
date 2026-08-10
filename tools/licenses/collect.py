#!/usr/bin/env python3
"""Collect the licences of everything this build links against, per component.

Derived, never maintained by hand: a hand-kept list is wrong the moment a
dependency changes and nobody notices.

Each component owns a conanfile, and `conan graph info` resolves exactly what
that component pulls in -- with the options this build actually used. Three
fields of the graph do the work no filesystem sweep could:

  context == "build"   a build tool (nasm, cmake). Not linked, not shipped.
  binary  == "Skip"    resolved but not needed here, because an option turned
                       it off. Listing it would credit code that is not there.
  license              the recipe's SPDX identifier, straight from conan.

A package is credited to the first component that requires it, so a library
shared by the engine and a plugin is listed once, under the engine.

Vendored submodules under 3rdparty/ are not conan packages; they are mapped
explicitly below, because who links them is a fact about our CMake, not
something conan can answer.

    tools/licenses/collect.py build -s . -o build/bin
"""

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

LICENSE_NAME = re.compile(r"(LICEN[CS]E|COPYING|NOTICE|COPYRIGHT)", re.IGNORECASE)

PACKAGE_FOLDER = re.compile(
    r'set\((?P<name>[A-Za-z0-9_.+-]+)_PACKAGE_FOLDER_RELEASE\s+"(?P<path>[^"]+)"\)'
)

# 3rdparty/<dir> -> the component that links it. A closed set that changes only
# when a submodule is added; an unmapped one still appears, under the engine.
SUBMODULE_COMPONENTS = {
    "Qt-Advanced-Docking-System": "Editor",
    "SDL_shadercross": "Engine",
    "c-periphery": "CPeriphery",
    "hap": "Hap",
    "libavbridge": "Engine",
    "libtess2": "Engine",
    "ufbx": "Engine",
}


def package_folders(build_dir: Path) -> dict[str, Path]:
    """conan package name -> package folder, from what CMakeDeps generated."""
    folders: dict[str, Path] = {}
    for data in sorted(build_dir.glob("*-release-*-data.cmake")):
        text = data.read_text(encoding="utf-8", errors="replace")
        for match in PACKAGE_FOLDER.finditer(text):
            folders[match.group("name")] = Path(match.group("path"))
    return folders


def graph_packages(conanfile: Path) -> list[dict]:
    """The host packages a conanfile actually links, with their metadata."""
    try:
        result = subprocess.run(
            ["conan", "graph", "info", str(conanfile), "--format=json"],
            capture_output=True,
            text=True,
            check=True,
        )
    except (subprocess.CalledProcessError, FileNotFoundError) as error:
        print(f"{conanfile}: {error}", file=sys.stderr)
        return []

    try:
        nodes = json.loads(result.stdout)["graph"]["nodes"].values()
    except (json.JSONDecodeError, KeyError):
        return []

    return [
        node
        for node in nodes
        if node.get("ref")
        and node.get("context") == "host"
        and node.get("binary") != "Skip"
        and not node.get("test")
    ]


def license_files(root: Path) -> list[Path]:
    # A conan package puts them in licenses/; a checkout keeps them at its root.
    directory = root / "licenses"
    candidates = directory.glob("*") if directory.is_dir() else root.glob("*")
    return sorted(
        path for path in candidates if path.is_file() and LICENSE_NAME.match(path.name)
    )


def components(source: Path) -> list[tuple[str, Path]]:
    """(display name, conanfile), engine and editor first so they claim shared
    packages before the plugins do."""
    found: list[tuple[str, Path]] = []
    for name, relative in (("Engine", "engine"), ("Editor", "editor")):
        conanfile = source / relative / "conanfile.py"
        if conanfile.is_file():
            found.append((name, conanfile))

    for directory in sorted((source / "plugins").glob("Phantom*")):
        conanfile = directory / "conanfile.py"
        # Only what this build has: an unbuilt plugin ships nothing to credit.
        if conanfile.is_file() and directory.name.removeprefix("Phantom"):
            found.append((directory.name.removeprefix("Phantom"), conanfile))
    return found


def toml_escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def spdx_of(node: dict) -> str:
    """A recipe's licence field, which is a list when the package is offered
    under more than one. Joined the way SPDX expresses a choice."""
    license_field = node.get("license") or ""
    if isinstance(license_field, (list, tuple)):
        return " OR ".join(str(item) for item in license_field)
    return str(license_field)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="the CMake build directory")
    parser.add_argument("-s", "--source", type=Path, default=Path("."))
    parser.add_argument("-o", "--out", type=Path, required=True)
    parser.add_argument(
        "--plugins",
        default="",
        help="comma-separated ids of the plugins this build enabled",
    )
    args = parser.parse_args()

    enabled = {p for p in args.plugins.split(",") if p}
    folders = package_folders(args.build)

    out = args.out / "licenses"
    third_party = out / "third_party"
    if third_party.exists():
        shutil.rmtree(third_party)

    entries: list[tuple[str, str, str, str]] = []  # component, name, spdx, file
    claimed: set[str] = set()

    def add(component: str, name: str, spdx: str, root: Path) -> None:
        if name in claimed:
            return
        files = license_files(root)
        if not files:
            return
        claimed.add(name)
        destination = third_party / name
        destination.mkdir(parents=True, exist_ok=True)
        for path in files:
            shutil.copy2(path, destination / path.name)
        entries.append(
            (component, name, spdx, f"licenses/third_party/{name}/{files[0].name}")
        )

    for component, conanfile in components(args.source):
        if component not in ("Engine", "Editor") and component not in enabled:
            continue
        for node in graph_packages(conanfile):
            name = node.get("name") or ""
            folder = folders.get(name)
            if name and folder and folder.is_dir():
                add(component, name, spdx_of(node), folder)

    for directory in sorted((args.source / "3rdparty").glob("*")):
        if not directory.is_dir():
            continue
        component = SUBMODULE_COMPONENTS.get(directory.name, "Engine")
        if component not in ("Engine", "Editor") and component not in enabled:
            continue
        add(component, directory.name, "", directory)

    lines = ["# Generated by tools/licenses/collect.py. Do not edit.", ""]
    for component, name, spdx, path in entries:
        lines += [
            "[[license]]",
            f'component = "{toml_escape(component)}"',
            f'name = "{toml_escape(name)}"',
            f'spdx = "{toml_escape(spdx)}"',
            f'file = "{toml_escape(path)}"',
            "",
        ]

    out.mkdir(parents=True, exist_ok=True)
    (out / "index.toml").write_text("\n".join(lines), encoding="utf-8")
    print(f"{len(entries)} licences -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
