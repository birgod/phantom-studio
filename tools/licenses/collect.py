#!/usr/bin/env python3
"""Collect the licences of everything a build ships, where it ships them.

Derived, never maintained by hand: a hand-kept list is wrong the moment a
dependency changes and nobody notices.

Each component owns a conanfile, and its install leaves the graph it resolved
beside its configs (build/conan/<bundle>/graph.json, cmake/PhConanInstall.cmake)
-- with the options this build actually used. Four fields of the graph do the
work no filesystem sweep could:

  context == "build"   a build tool (nasm, cmake). Not linked, not shipped.
  dependencies         who links whom. A package counts when the conanfile
                       asks for it, or when one that counts links it or
                       compiles its headers in; a package only run by another
                       (automake for libtool's libtoolize) is a tool too.
  binary  == "Skip"    resolved but not needed here, because an option turned
                       it off. Listing it would credit code that is not there.
  license              the recipe's SPDX identifier, straight from conan.
  package_folder       where the package is, and its licenses/ in it.

Two places ship, and each carries its own:

  app      The engine and the editor, into <out>/licenses/index.toml, which
           the About dialog reads through exe://. A package both require is
           listed once, under the engine.

               tools/licenses/collect.py app build -s . -o build/bin

  plugin   One plugin, into its bundle: the texts under licenses/third_party/
           and, on stdout, the [[license]] tables cmake/PhPluginBundle.cmake
           appends to the staged plugin.toml. A .phplugin is handed out on its
           own, so it credits everything it carries, whatever the application
           credits too.

               tools/licenses/collect.py plugin build/bin/plugins/Foo \\
                   --graph build/conan/plugins-PhantomFoo/graph.json \\
                   --manifest plugins/PhantomFoo/plugin.toml \\
                   --extra foo-sdk=<a licence file, or a folder of them>

Vendored submodules under 3rdparty/ are not conan packages; they are mapped
explicitly below, because who links them is a fact about our CMake, not
something conan can answer. Files copied into our own tree (the editor's icons)
are mapped the same way, their licence read from the upstream checkout their
copying tool keeps in .cache/.

Neither is a Qt that comes from the system rather than from conan, and that is
the one a Windows package copies its Qt libraries out of. It is found through
the Qt6_DIR the build configured with -- see qt_licence().
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path
from typing import NamedTuple

LICENSE_NAME = re.compile(r"(LICEN[CS]E|COPYING|NOTICE|COPYRIGHT)", re.IGNORECASE)

# 3rdparty/<dir> -> the component that links it. A closed set that changes only
# when a submodule is added; an unmapped one still appears, under the engine.
SUBMODULE_COMPONENTS = {
    "QFlexDock": "Editor",
    "libavbridge": "Engine",
}

# The components the application ships, engine first so it claims what both
# require. The conanfile's folder, relative to the source, is also the name of
# its install's folder under build/conan/.
APP_COMPONENTS = (("Engine", "engine"), ("Editor", "editor"))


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


class Package(NamedTuple):
    name: str
    spdx: str
    folder: Path


class Correction(NamedTuple):
    name: str
    spdx: str
    file: str  # in the package folder


# A package whose recipe credits something other than what is linked of it.
# libtool's licenses/ is the GPL of the tool; what links is libltdl, LGPL with
# an exception, whose text the package keeps with the copy of libltdl's source
# that libtoolize hands out.
PACKAGE_CORRECTIONS = {
    "libtool": Correction(
        "libltdl", "LGPL-2.1-or-later WITH Libtool-exception", "res/libtool/COPYING.LIB"
    ),
}


def corrected(package: Package) -> Package:
    correction = PACKAGE_CORRECTIONS.get(package.name)
    if not correction:
        return package
    file = package.folder / correction.file
    if not file.is_file():
        # The recipe moved it: credited as the recipe says, and told, rather
        # than not at all.
        print(f"{file}: not found -- {package.name} is credited as its recipe says",
              file=sys.stderr)
        return package
    return Package(correction.name, correction.spdx, file)


def spdx_of(node: dict) -> str:
    """A recipe's licence field, which is a list when the package is offered
    under more than one. Joined the way SPDX expresses a choice."""
    license_field = node.get("license") or ""
    if isinstance(license_field, (list, tuple)):
        return " OR ".join(str(item) for item in license_field)
    return str(license_field)


def graph_packages(graph: Path) -> list[Package]:
    """The host packages an install actually links, from the graph it left."""
    try:
        nodes = json.loads(graph.read_text(encoding="utf-8"))["graph"]["nodes"]
    except (OSError, json.JSONDecodeError, KeyError) as error:
        print(f"{graph}: {error}", file=sys.stderr)
        return []

    def shipped(node: dict) -> bool:
        return (
            bool(node.get("ref"))
            and node.get("context") == "host"
            and node.get("binary") != "Skip"
            and not node.get("test")
        )

    def wanted(edge: dict, linked_only: bool) -> bool:
        if not edge.get("direct") or edge.get("build"):
            return False
        return not linked_only or bool(edge.get("libs") or edge.get("headers"))

    # From what the conanfile requires (a runtime it ships whole, too), along
    # what each of them links.
    root = nodes.get("0", {})
    pending = [key for key, edge in root.get("dependencies", {}).items()
               if wanted(edge, linked_only=False)]
    credited: list[str] = []
    while pending:
        key = pending.pop()
        node = nodes.get(key)
        if key in credited or not node or not shipped(node):
            continue
        credited.append(key)
        pending += [dependency for dependency, edge in node.get("dependencies", {}).items()
                    if wanted(edge, linked_only=True)]

    packages = []
    for key in sorted(credited, key=list(nodes).index):
        node = nodes[key]
        name = node.get("name") or ""
        if not name or not node.get("package_folder"):
            continue
        packages.append(corrected(Package(name, spdx_of(node), Path(node["package_folder"]))))
    return packages


def license_files(root: Path) -> tuple[Path, list[Path]]:
    """(the folder they are relative to, the licence files) of a package or a
    checkout. A conan package's licenses/ holds what its recipe chose to put
    there, all of it licence material (.NET's third-party notices among it);
    a checkout keeps them at its root, among everything else. A file is
    named by whoever passed it, and is one."""
    if root.is_file():
        return root.parent, [root]
    directory = root / "licenses"
    if directory.is_dir():
        return directory, sorted(p for p in directory.rglob("*") if p.is_file())
    return root, sorted(
        p for p in root.glob("*") if p.is_file() and LICENSE_NAME.match(p.name)
    )


def shown_license(base: Path, files: list[Path], spdx: str) -> Path:
    """The one of a package's licence files the dialog opens.

    A file called a licence, when there is one, and the package's own: a folder
    further down is of something it contains (thorvg's jerryscript/). Of several
    side by side, the one named for the licence the package is credited under --
    Eigen is MPL-2.0 and keeps COPYING.APACHE, for a part of it, beside
    COPYING.MPL2."""
    # "MPL" of MPL-2.0: file names spell the version their own way.
    families = [word[0] for word in map(re.compile(r"[A-Za-z]+").match,
                                        re.split(r"[\s()]+", spdx))
                if word and word[0] not in ("OR", "AND", "WITH")]
    # Offered under the GPL or another (hidapi), it is the other we take:
    # nothing under the GPL is linked (CONTRIBUTING.md).
    families.sort(key=lambda family: family in ("GPL", "AGPL"))

    def rank(path: Path) -> tuple[bool, int, int]:
        # As a word of its own, or before a version (GPLv2): the LGPL is not
        # the GPL.
        named = [bool(re.search(rf"(?<![a-z]){family}(?=v\d|[^a-z]|$)", path.name,
                                re.IGNORECASE))
                 for family in families]
        return (
            not LICENSE_NAME.match(path.name),
            len(path.relative_to(base).parts),
            named.index(True) if True in named else len(named),
        )

    return min(files, key=rank)


def same_path(a: Path, b: Path) -> bool:
    return os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


class Collector:
    """Copies licence texts under <out>/licenses/third_party/<name>/ and keeps
    the entries that point at them, each name once."""

    def __init__(self, out: Path) -> None:
        self.third_party = out / "licenses" / "third_party"
        if self.third_party.exists():
            shutil.rmtree(self.third_party)
        self.entries: list[tuple[str, str, str, str]] = []  # component, name, spdx, file
        self.claimed: set[str] = set()
        self.folders: list[Path] = []  # the package folders credited

    def add(self, component: str, name: str, spdx: str, root: Path) -> bool:
        if name.lower() in self.claimed:
            return False
        base, files = license_files(root)
        if not files:
            return False
        self.claimed.add(name.lower())
        self.folders.append(root)
        destination = self.third_party / name
        for path in files:
            target = destination / path.relative_to(base)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
        shown = shown_license(base, files, spdx)
        self.entries.append(
            (
                component,
                name,
                spdx,
                f"licenses/third_party/{name}/{shown.relative_to(base).as_posix()}",
            )
        )
        return True

    def write_text(self, component: str, name: str, spdx: str, text: str) -> None:
        destination = self.third_party / name
        destination.mkdir(parents=True, exist_ok=True)
        (destination / "LICENSE").write_text(text, encoding="utf-8")
        self.claimed.add(name.lower())
        self.entries.append(
            (component, name, spdx, f"licenses/third_party/{name}/LICENSE")
        )

    def credited(self, folder: Path) -> bool:
        return any(same_path(folder, known) for known in self.folders)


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
    if not license_files(root)[1]:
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
    return root if license_files(root)[1] else None


def toml_escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def license_tables(entries, with_component: bool) -> list[str]:
    lines = []
    for component, name, spdx, path in entries:
        lines.append("[[license]]")
        if with_component:
            lines.append(f'component = "{toml_escape(component)}"')
        lines += [
            f'name = "{toml_escape(name)}"',
            f'spdx = "{toml_escape(spdx)}"',
            f'file = "{toml_escape(path)}"',
            "",
        ]
    return lines


def collect_app(args: argparse.Namespace) -> int:
    collector = Collector(args.out)

    for component, relative in APP_COMPONENTS:
        if not (args.source / relative / "conanfile.py").is_file():
            continue
        graph = args.build / "conan" / relative / "graph.json"
        if not graph.is_file():
            # A build without Conan has nothing of conan's to credit.
            print(f"{graph}: no install graph -- {component} credits no "
                  "conan package", file=sys.stderr)
            continue
        for package in graph_packages(graph):
            collector.add(component, package.name, package.spdx, package.folder)

    # After the graph, so a Qt that conan built is credited from its package
    # like everything else and this only speaks for one conan knows nothing of.
    if args.qt and "qt" not in collector.claimed:
        found = qt_licence(args.qt)
        if found:
            version, text = found
            collector.write_text(
                "Editor", "qt", "LGPL-3.0-only", QT_NOTICE.format(version=version) + text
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
        collector.add(component, directory.name, "", directory)

    for name, asset in VENDORED_ASSETS.items():
        root = vendored_licence(args.source, asset)
        if root:
            collector.add(asset.component, name, asset.spdx, root)
        elif any(args.source.glob(asset.files)):
            print(
                f"{asset.cache}: no licence file -- {name} ships uncredited",
                file=sys.stderr,
            )

    lines = ["# Generated by tools/licenses/collect.py. Do not edit.", ""]
    lines += license_tables(collector.entries, with_component=True)
    (args.out / "licenses").mkdir(parents=True, exist_ok=True)
    (args.out / "licenses" / "index.toml").write_text("\n".join(lines), encoding="utf-8")
    print(f"{len(collector.entries)} licences -> {args.out / 'licenses'}")
    return 0


def collect_plugin(args: argparse.Namespace) -> int:
    collector = Collector(args.bundle)

    # What the plugin's own plugin.toml declares stands: the build does not
    # credit the same name a second time.
    if args.manifest:
        with args.manifest.open("rb") as handle:
            declared = tomllib.load(handle).get("license", [])
        collector.claimed.update(
            str(entry.get("name", "")).lower() for entry in declared if entry.get("name")
        )

    if args.graph:
        for package in graph_packages(args.graph):
            collector.add("", package.name, package.spdx, package.folder)

    # What the graph does not know of: the licences found with the libraries
    # the bundle vendors, and those the plugin names. A folder that is a
    # package the graph credited is that package, already listed.
    for extra in args.extra:
        name, _, path = extra.partition("=")
        if name and path and not collector.credited(Path(path)):
            collector.add("", name, "", Path(path))

    # As bytes: text mode on Windows would write CRLF, in the locale's code page.
    text = "\n".join(license_tables(collector.entries, with_component=False))
    sys.stdout.buffer.write(text.encode("utf-8"))
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    modes = parser.add_subparsers(dest="mode", required=True)

    app = modes.add_parser("app", help="the engine's and the editor's")
    app.add_argument("build", type=Path, help="the CMake build directory")
    app.add_argument("-s", "--source", type=Path, default=Path("."))
    app.add_argument("-o", "--out", type=Path, required=True)
    app.add_argument("--qt", type=Path, help="the Qt6_DIR this build configured with")

    plugin = modes.add_parser("plugin", help="one plugin's, into its bundle")
    plugin.add_argument("bundle", type=Path, help="the plugin's bundle directory")
    plugin.add_argument("--graph", type=Path, help="its conan install's graph.json")
    plugin.add_argument("--manifest", type=Path, help="its source plugin.toml")
    plugin.add_argument(
        "--extra",
        action="append",
        default=[],
        metavar="NAME=PATH",
        help="a licence the graph does not know of: a file, or a folder holding "
        "them (in its licenses/, or at its top)",
    )

    args = parser.parse_args()
    return collect_app(args) if args.mode == "app" else collect_plugin(args)


if __name__ == "__main__":
    sys.exit(main())
