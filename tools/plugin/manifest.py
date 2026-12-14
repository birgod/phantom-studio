#!/usr/bin/env python3
"""Turn a plugin.toml into CMake variables.

The manifest is the single source of truth for a plugin's identity and its
dependencies; this is how the build reads it, so nothing has to be declared
twice. CMake has no TOML parser, and the Python that Conan already requires
has one in the standard library since 3.11.

Usage: manifest.py <plugin.toml> <out.cmake>
"""

import sys
import tomllib
from pathlib import Path


def cmake_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cmake_list(values: list[str]) -> str:
    return cmake_string(";".join(values))


PLATFORMS = ("linux-x64", "linux-arm64", "windows-x64", "macos-arm64")
CI = ("pr", "changed", "manual")


def build_section(source: Path, manifest: dict) -> dict:
    """[build]: where the plugin builds and when CI builds it (tools/ci/plan.py).
    The runtime does not read it."""
    build = manifest.get("build", {})
    platforms = build.get("platforms", list(PLATFORMS))
    unknown = [p for p in platforms if p not in PLATFORMS]
    if unknown or not platforms:
        raise ValueError(f"{source}: build.platforms: {unknown or 'empty'}; "
                         f"one or more of {', '.join(PLATFORMS)}")
    if build.get("ci", "changed") not in CI:
        raise ValueError(f"{source}: build.ci is one of {', '.join(CI)}")
    return {"platforms": platforms, "requires": build.get("requires", []),
            "ci": build.get("ci", "changed")}


def python_section(source: Path, manifest: dict, depends: list[dict]) -> dict:
    """[extensions.python]: a folder of the bundle put on the interpreter's
    sys.path (site_packages), and the packages the build installs into it from
    PyPI (requirements: a lock file beside plugin.toml, every package pinned
    with its hashes). They are installed by PhantomPython's own interpreter,
    so the plugin depends on Python."""
    python = manifest.get("extensions", {}).get("python", {})
    requirements = python.get("requirements", "")
    if not requirements:
        return {"requirements": "", "site_packages": ""}
    site_packages = python.get("site_packages", "")
    if not site_packages:
        raise ValueError(f"{source}: extensions.python.requirements needs "
                         "site_packages, the folder they are installed into")
    if not any(d.get("id") == "Python" for d in depends):
        raise ValueError(f"{source}: extensions.python.requirements needs a "
                         '[[depends]] id = "Python": its interpreter installs them')
    path = (source.parent / requirements).resolve()
    if not path.is_file():
        raise ValueError(f"{source}: extensions.python.requirements: no {path}")
    return {"requirements": path.as_posix(), "site_packages": site_packages}


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2

    source, output = Path(sys.argv[1]), Path(sys.argv[2])
    with source.open("rb") as handle:
        manifest = tomllib.load(handle)

    plugin = manifest.get("plugin", {})
    if "id" not in plugin:
        print(f"{source}: plugin.id is missing", file=sys.stderr)
        return 1

    try:
        build = build_section(source, manifest)
    except ValueError as error:
        print(error, file=sys.stderr)
        return 1

    depends = manifest.get("depends", [])
    try:
        python = python_section(source, manifest, depends)
    except ValueError as error:
        print(error, file=sys.stderr)
        return 1
    # Split by kind: a linked dependency becomes a link library and an rpath
    # entry, an ordinary one only orders the load.
    linked = [d["id"] for d in depends if d.get("link")]
    ordinary = [d["id"] for d in depends if not d.get("link")]

    lines = [
        "# Generated from plugin.toml by tools/plugin/manifest.py. Do not edit.",
        f"set(PH_PLUGIN_ID {cmake_string(plugin['id'])})",
        f"set(PH_PLUGIN_NAME {cmake_string(plugin.get('name', plugin['id']))})",
        f"set(PH_PLUGIN_VERSION {cmake_string(plugin.get('version', '0.0.0'))})",
        f"set(PH_PLUGIN_MODULE {cmake_string(plugin.get('module', plugin['id']))})",
        f"set(PH_PLUGIN_DESCRIPTION {cmake_string(plugin.get('description', ''))})",
        f"set(PH_PLUGIN_CATEGORY {cmake_string(plugin.get('category', ''))})",
        "set(PH_PLUGIN_DEFAULT_ENABLED "
        f"{'ON' if plugin.get('default_enabled', True) else 'OFF'})",
        f"set(PH_PLUGIN_DEPENDS {cmake_list(ordinary)})",
        f"set(PH_PLUGIN_LINK_DEPENDS {cmake_list(linked)})",
        f"set(PH_PLUGIN_PLATFORMS {cmake_list(build['platforms'])})",
        f"set(PH_PLUGIN_PYTHON_REQUIREMENTS {cmake_string(python['requirements'])})",
        f"set(PH_PLUGIN_PYTHON_SITE_PACKAGES {cmake_string(python['site_packages'])})",
        "",
    ]

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
