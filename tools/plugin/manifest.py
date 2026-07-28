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

    depends = manifest.get("depends", [])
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
        "",
    ]

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
