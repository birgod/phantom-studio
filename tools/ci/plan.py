#!/usr/bin/env python3
"""Says what CI builds: which platforms, and which plugins on each.

    tools/ci/plan.py <base commit>        a change: what it touched decides
    tools/ci/plan.py --all                everything CI can build (nightly)
    tools/ci/plan.py --list <platform>    the plugins a change to the engine builds there

    --plugins "A B"   adds plugins, manual ones included (a run started by hand)
    --platform P      that platform alone
    --secrets "A B"   the secrets this run has: a plugin whose SDK comes with
                      one it has not is left out (tools/ci/sdk.py)

Writes `matrix` (the build job's strategy) and `build` (whether there is any)
to $GITHUB_OUTPUT, or prints them.

The plugins' plugin.toml [build] says where each builds (platforms) and when
(ci): "pr" with every change to the engine, "changed" when it or a plugin it
depends on changed and every night, "manual" only when asked (an SDK CI does
not have, a toolchain it does not set up). An SDK CI fetches comes with a
secret, which a pull request from a fork does not get.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# A failed realtime test says nothing about the code on a shared VM's clock
# (tools/ci/realtime-tests.txt).
PLATFORMS = {
    "linux-x64": {"name": "Linux x64", "runner": "ubuntu-24.04",
                  "generator": "Unix Makefiles", "jobs": 4},
    "linux-arm64": {"name": "Linux arm64", "runner": "ubuntu-24.04-arm",
                    "generator": "Unix Makefiles", "jobs": 4},
    "windows-x64": {"name": "Windows x64", "runner": "windows-2025",
                    "generator": "Ninja", "jobs": 4, "realtime": False},
    # 3 cores and 7 GB: one compile of the heaviest sources takes 2 GB.
    "macos-arm64": {"name": "macOS arm64", "runner": "macos-26",
                    "generator": "Unix Makefiles", "jobs": 3,
                    "realtime": False},
}

# Changes nothing CI builds or runs.
DOCUMENTS = re.compile(
    r"(\.md$|^docs/|^branding/|^\.github/(ISSUE_TEMPLATE|PULL_REQUEST_TEMPLATE)"
    r"|^LICENSE|^\.gitignore$|^\.github/workflows/sanitize\.yml$)"
)


class Plugin:
    def __init__(self, directory: Path):
        manifest = tomllib.loads((directory / "plugin.toml").read_text())
        build = manifest.get("build", {})
        self.id = manifest["plugin"]["id"]
        self.directory = directory.name
        self.platforms = build.get("platforms", list(PLATFORMS))
        self.ci = build.get("ci", "changed")
        self.depends = [d["id"] for d in manifest.get("depends", [])]
        # An SDK with no [build.sdk.<name>] is not CI's: ci = "manual" says so.
        sdks = build.get("sdk", {})
        self.secrets = {sdks[need.removeprefix("sdk:")]["secret"]
                        for need in build.get("requires", [])
                        if need.startswith("sdk:") and need.removeprefix("sdk:") in sdks}
        conanfile = directory / "conanfile.py"
        self.conanfile = conanfile.read_text() if conanfile.exists() else ""


def read_plugins() -> dict[str, Plugin]:
    plugins = {}
    for manifest in sorted((ROOT / "plugins").glob("*/plugin.toml")):
        plugin = Plugin(manifest.parent)
        plugins[plugin.id] = plugin
    return plugins


def dependents(plugins: dict[str, Plugin], ids: set[str]) -> set[str]:
    """ids and every plugin that depends on one of them, however indirectly:
    a change to what a plugin links or loads after can break it."""
    found = set(ids)
    while True:
        more = {p.id for p in plugins.values()
                if p.id not in found and found.intersection(p.depends)}
        if not more:
            return found
        found |= more


def changed_files(base: str) -> list[str] | None:
    """None when the base is not a commit here (a new branch, a force push)."""
    try:
        out = subprocess.run(["git", "diff", "--name-only", base, "HEAD"], cwd=ROOT,
                             check=True, capture_output=True, text=True).stdout
    except subprocess.CalledProcessError:
        return None
    return out.splitlines()


def touched(plugins: dict[str, Plugin], files: list[str]) -> tuple[bool, set[str]]:
    """Whether the change reaches the engine (everything builds against it),
    and which plugins it changes."""
    by_directory = {p.directory: p for p in plugins.values()}
    engine, ids = False, set()
    for path in files:
        if DOCUMENTS.search(path):
            continue
        match = re.match(r"plugins/([^/]+)/", path)
        if match and match.group(1) in by_directory:
            ids.add(by_directory[match.group(1)].id)
            continue
        # A recipe several plugins share: the plugins that require it, by
        # name or through phantom_shared's require_<name>().
        match = re.match(r"plugins/conan/recipes/([^/]+)/", path)
        if match:
            names = (f'"{match.group(1)}/', f"require_{match.group(1)}(")
            ids |= {p.id for p in plugins.values()
                    if any(name in p.conanfile for name in names)}
            continue
        if path.startswith("plugins/conan/"):
            ids |= {p.id for p in plugins.values() if "phantom_shared" in p.conanfile}
            continue
        engine = True
    return engine, ids


def plan(plugins: dict[str, Plugin], engine: bool, ids: set[str],
         everything: bool) -> dict[str, list[str]]:
    """Platform -> the plugins to enable there. A platform with nothing to
    build is left out. plugins holds only those the run can build."""
    ids = {i for i in dependents(plugins, ids)
           if i in plugins and plugins[i].ci != "manual"}
    builds = {}
    for platform in PLATFORMS:
        wanted = set(ids)
        if engine or everything:
            wanted |= {p.id for p in plugins.values()
                       if p.ci == "pr" or (everything and p.ci == "changed")}
        wanted = sorted(i for i in wanted if platform in plugins[i].platforms)
        if engine or everything or wanted:
            builds[platform] = wanted
    return builds


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("base", nargs="?")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--list", metavar="PLATFORM", choices=PLATFORMS)
    parser.add_argument("--plugins", default="")
    parser.add_argument("--platform", choices=PLATFORMS)
    parser.add_argument("--secrets", default="")
    args = parser.parse_args()
    plugins = read_plugins()

    asked = set(args.plugins.split())
    unknown = asked - plugins.keys()
    if unknown:
        print(f"No such plugin: {' '.join(sorted(unknown))}", file=sys.stderr)
        return 1

    # Left out after touched(): a change to one is still not the engine's.
    secrets = set(args.secrets.split())
    without = sorted(i for i, p in plugins.items() if not p.secrets <= secrets)
    if without:
        print(f"No SDK for: {' '.join(without)}", file=sys.stderr)
    buildable = {i: p for i, p in plugins.items() if i not in without}
    asked -= set(without)

    if args.list:
        print(";".join(plan(buildable, True, set(), False)[args.list]))
        return 0

    if args.all:
        builds = plan(buildable, True, set(), True)
    else:
        files = changed_files(args.base) if args.base else None
        if files is None:
            engine, ids = True, set()
        else:
            engine, ids = touched(plugins, files)
        builds = plan(buildable, engine, ids, False)
        print(f"Engine: {'changed' if engine else 'unchanged'}; plugins: "
              f"{' '.join(sorted(ids)) or 'none'}", file=sys.stderr)

    # Asked for by hand: built wherever they build, manual or not.
    for platform in PLATFORMS:
        extra = {i for i in asked if platform in plugins[i].platforms}
        if extra:
            builds[platform] = sorted(set(builds.get(platform, [])) | extra)

    include = [{"platform": platform, **PLATFORMS[platform],
                "plugins": ";".join(builds[platform])}
               for platform in PLATFORMS if platform in builds
               and args.platform in (None, platform)]
    for entry in include:
        print(f"{entry['platform']}: {entry['plugins'] or '(none)'}", file=sys.stderr)

    outputs = {"matrix": json.dumps({"include": include}),
               "build": "true" if include else "false"}
    target = os.environ.get("GITHUB_OUTPUT")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            for key, value in outputs.items():
                handle.write(f"{key}={value}\n")
    else:
        for key, value in outputs.items():
            print(f"{key}={value}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
