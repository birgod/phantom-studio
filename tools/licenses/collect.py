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
something conan can answer. Files copied into our own tree (the editor's icons)
are mapped the same way, their licence read from the upstream checkout their
copying tool keeps in .cache/.

Neither is a Qt that comes from the system rather than from conan, and that is
the one a Windows package copies its Qt libraries out of. It is found through
the Qt6_DIR the build configured with -- see qt_licence().

    tools/licenses/collect.py build -s . -o build/bin
"""

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

LICENSE_NAME = re.compile(r"(LICEN[CS]E|COPYING|NOTICE|COPYRIGHT)", re.IGNORECASE)

PACKAGE_FOLDER = re.compile(
    r'set\((?P<name>[A-Za-z0-9_.+-]+)_PACKAGE_FOLDER_RELEASE\s+"(?P<path>[^"]+)"\)'
)

# 3rdparty/<dir> -> the component that links it. A closed set that changes only
# when a submodule is added; an unmapped one still appears, under the engine.
SUBMODULE_COMPONENTS = {
    "QFlexDock": "Editor",
    "SDL_shadercross": "Engine",
    "libavbridge": "Engine",
}


class VendoredAsset(NamedTuple):
    component: str
    spdx: str
    files: str  # glob, relative to the source, of what ships; none, no credit
    sync: str  # the script that pins the upstream and fills the cache
    cache: str  # where that script checks the upstream out, LICENSE included


# Third-party files copied into our own tree rather than linked. Neither conan
# nor 3rdparty/ knows of them, so without this they ship uncredited. Their
# licence is not kept beside them: it is read from the upstream checkout the
# copying tool already makes, at the version it pins, so it is the text of
# exactly what was copied.
VENDORED_ASSETS = {
    "tabler-icons": VendoredAsset(
        component="Editor",
        spdx="MIT",
        files="editor/src/icons/*.svg",
        sync="tools/icon/sync.py",
        cache=".cache/tabler-icons",
    ),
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


QT_VERSION = re.compile(r'set\(PACKAGE_VERSION "(?P<version>[0-9.]+)"\)')

# What goes above Qt's own licence file. The LGPL asks for more than the text:
# a notice that the library is used and under which licence, its copyright
# notice wherever ours is shown, and where its source can be had. Each line
# here has to stay true of the build: Qt is linked as shared libraries, and
# they are the ones Qt publishes, unmodified.
QT_NOTICE = """\
Qt {version}

This application uses the Qt Toolkit under the terms of the GNU Lesser General
Public License version 3 (LGPL-3.0-only).

The Qt Toolkit is Copyright (C) The Qt Company Ltd. and other contributors.

Qt is linked dynamically. Its libraries are separate files beside the
application, unmodified from the ones The Qt Company publishes, and may be
replaced with a modified build of Qt.

The source code of Qt is available from https://download.qt.io/ and
https://code.qt.io/.

Qt itself contains third-party components under licences of their own. They
are listed in the Qt documentation: https://doc.qt.io/qt-6/licenses-used-in-qt.html

The text below is the licence file distributed with Qt, which holds the
GNU General Public License version 3 and the GNU Lesser General Public License
version 3 in full.

--------------------------------------------------------------------------------

"""


def qt_licence(qt_dir: Path) -> tuple[str, str] | None:
    """(version, text of Qt's licence file) for the Qt at `qt_dir`, which is
    Qt6_DIR: <prefix>/lib/cmake/Qt6.

    The texts are read from the installation rather than kept here. Qt's own
    installer lays them out as <root>/Licenses beside <root>/<version>/<kit>;
    a Qt from anywhere else (a distribution's, aqtinstall's) does not carry
    them at a place this knows, and is reported instead of guessed at.
    """
    version_file = qt_dir / "Qt6ConfigVersionImpl.cmake"
    if not version_file.is_file():
        return None
    match = QT_VERSION.search(
        version_file.read_text(encoding="utf-8", errors="replace")
    )
    if not match:
        return None

    prefix = qt_dir.parents[2]
    # A distribution's Qt sits at /usr, which has no <root> two levels up.
    if len(prefix.parents) < 2:
        return None
    licence = prefix.parents[1] / "Licenses" / "LICENSE"
    if not licence.is_file():
        return None
    text = licence.read_text(encoding="utf-8", errors="replace")
    return match.group("version"), text


def vendored_licence(source: Path, asset: VendoredAsset) -> Path | None:
    """The directory holding `asset`'s licence, or None when nothing of it
    ships or the licence cannot be had.

    The cache is gitignored, so a fresh checkout has none: its sync script is
    run to make one, which needs network the first time and is a no-op after.
    """
    if not any(source.glob(asset.files)):
        return None
    root = source / asset.cache
    if not license_files(root):
        try:
            subprocess.run(
                [sys.executable, str(source / asset.sync)],
                capture_output=True,
                text=True,
                check=True,
            )
        except (subprocess.CalledProcessError, OSError) as error:
            detail = getattr(error, "stderr", "") or error
            print(f"{asset.sync}: {detail}", file=sys.stderr)
            return None
    return root if license_files(root) else None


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
    parser.add_argument(
        "--qt",
        type=Path,
        help="the Qt6_DIR this build configured with",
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

    # After the graph, so a Qt that conan built is credited from its package
    # like everything else and this only speaks for one conan knows nothing of.
    if args.qt and "qt" not in claimed:
        found = qt_licence(args.qt)
        if found:
            version, text = found
            destination = third_party / "qt"
            destination.mkdir(parents=True, exist_ok=True)
            (destination / "LICENSE").write_text(
                QT_NOTICE.format(version=version) + text, encoding="utf-8"
            )
            claimed.add("qt")
            entries.append(
                ("Editor", "qt", "LGPL-3.0-only", "licenses/third_party/qt/LICENSE")
            )
        else:
            print(
                f"{args.qt}: no licence file found for this Qt -- it is not "
                "credited, and a package that ships its libraries needs it to be",
                file=sys.stderr,
            )

    for directory in sorted((args.source / "3rdparty").glob("*")):
        if not directory.is_dir():
            continue
        component = SUBMODULE_COMPONENTS.get(directory.name, "Engine")
        if component not in ("Engine", "Editor") and component not in enabled:
            continue
        add(component, directory.name, "", directory)

    for name, asset in VENDORED_ASSETS.items():
        root = vendored_licence(args.source, asset)
        if root:
            add(asset.component, name, asset.spdx, root)
        elif any(args.source.glob(asset.files)):
            print(
                f"{asset.cache}: no licence file -- {name} ships uncredited",
                file=sys.stderr,
            )

    lines =["# Generated by tools/licenses/collect.py. Do not edit.", ""]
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
