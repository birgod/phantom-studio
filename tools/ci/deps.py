#!/usr/bin/env python3
"""CI's Conan packages, kept on a GitHub release (ci-deps): too many for the
10 GB of Actions' cache, free and unlimited there, and readable by anyone.

    tools/ci/deps.py restore <platform> <plugins>   before configure
    tools/ci/deps.py pack <platform> <graphs> <out> after configure (PH_CONAN_GRAPH_DIR,
                                                    PH_CI_PLUGINS, PH_CI_CONFIGURED)
    tools/ci/deps.py publish <dir>                  upload what pack made
    tools/ci/deps.py missing <plan matrix>          what no asset holds yet, one plugin each
    tools/ci/deps.py ready <plan matrix>            the plan without what has no packages

One asset per conanfile and platform (a bundle): every package that
conanfile's install used, <platform>-<bundle>-<hash>.tgz. The hash is of what
decides the packages: the conanfile, the recipes exported beside it, the CI's
Conan profile and version. An install that still had to build something packs
its bundle again, whatever the hash says: a runner's compiler that changed
under the same profile changes package ids, and the store follows.

gh does the talking (GH_TOKEN, GH_REPO).
"""

import gzip
import hashlib
import json
import os
import subprocess
import sys
import tarfile
import tempfile
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RELEASE = "ci-deps"
# What a .none marker says: a release refuses an empty asset.
NONE = "Not installed on this platform.\n"
OS = {"linux": "linux", "windows": "windows", "macos": "macos"}


def gh(*args: str, check: bool = True) -> subprocess.CompletedProcess:
    result = subprocess.run(["gh", *args], capture_output=True, text=True)
    if check and result.returncode != 0:
        sys.stderr.write(result.stderr)
        result.check_returncode()
    return result


def conan(*args: str) -> str:
    result = subprocess.run(["conan", *args], capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stderr)
        result.check_returncode()
    return result.stdout


def intact(path: Path) -> bool:
    """Reads the whole archive: a bundle has reached the release corrupt.
    Through to the end of the stream, where gzip checks its CRC: tarfile takes
    the first header it cannot read for the end of the archive."""
    try:
        with gzip.open(path) as stream:
            while stream.read(1 << 20):
                pass
        with tarfile.open(path, "r:gz") as archive:
            for _ in archive:
                pass
        return True
    except (OSError, EOFError, zlib.error, tarfile.TarError):
        return False


def assets() -> dict[str, str]:
    """Name -> creation time of what the release holds; none without it."""
    result = gh("release", "view", RELEASE, "--json", "assets", check=False)
    if result.returncode != 0:
        return {}
    return {a["name"]: a["createdAt"] for a in json.loads(result.stdout)["assets"]}


def bundle_name(directory: Path) -> str:
    """As cmake/PhConanInstall.cmake names the graph of an install."""
    if directory == ROOT:
        return "root"
    return directory.relative_to(ROOT).as_posix().replace("/", "-")


def bundle_directory(name: str) -> Path:
    return ROOT if name == "root" else ROOT / name.replace("-", "/")


def files_under(directory: Path) -> list[Path]:
    return sorted(p for p in directory.rglob("*") if p.is_file()) if directory.is_dir() else []


def bundle_hash(platform: str, directory: Path) -> str:
    inputs = [directory / "conanfile.py", ROOT / "tools/ci/requirements.txt"]
    inputs += files_under(directory / "conan")
    inputs += files_under(ROOT / "conan/recipes")
    inputs += files_under(ROOT / "tools/ci/conan" / OS[platform.split("-")[0]])
    if directory.parent == ROOT / "plugins":
        inputs += files_under(ROOT / "plugins/conan")
    digest = hashlib.sha256()
    for path in inputs:
        digest.update(path.relative_to(ROOT).as_posix().encode())
        digest.update(path.read_bytes())
    return digest.hexdigest()[:16]


def asset_stem(platform: str, bundle: str) -> str:
    return f"{platform}-{bundle}-{bundle_hash(platform, bundle_directory(bundle))}"


def stored(held: dict[str, str], stem: str) -> str | None:
    """The asset of that stem: .tgz, or .none for a conanfile CMake does not
    install on that platform (it returns first) and that no one should try
    to build again every night."""
    for name in (f"{stem}.tgz", f"{stem}.none"):
        if name in held:
            return name
    return None


def plugin_directories() -> dict[str, tuple[Path, list[str]]]:
    """Plugin id -> its folder and the plugins it links (CMake enables those)."""
    plugins = {}
    for manifest in (ROOT / "plugins").glob("*/plugin.toml"):
        data = tomllib.loads(manifest.read_text())
        links = [d["id"] for d in data.get("depends", []) if d.get("link")]
        plugins[data["plugin"]["id"]] = (manifest.parent, links)
    return plugins


def bundles_for(plugins: list[str]) -> list[str]:
    known = plugin_directories()
    wanted, pending = set(), list(plugins)
    while pending:
        plugin = pending.pop()
        if plugin in wanted or plugin not in known:
            continue
        wanted.add(plugin)
        pending += known[plugin][1]
    directories = [ROOT, ROOT / "engine", ROOT / "editor"]
    directories += sorted(known[p][0] for p in wanted)
    return [bundle_name(d) for d in directories if (d / "conanfile.py").exists()]


def restore(platform: str, plugins: str) -> int:
    held = assets()
    with tempfile.TemporaryDirectory() as temporary:
        for bundle in bundles_for([p for p in plugins.split(";") if p]):
            exact = stored(held, asset_stem(platform, bundle))
            if exact and exact.endswith(".none"):
                continue
            # Another hash of the same bundle saves building what did not change.
            prefix = f"{platform}-{bundle}-"
            older = sorted((t, n) for n, t in held.items() if n.startswith(prefix)
                           and n.endswith(".tgz") and "-" not in n[len(prefix):])
            name = exact or (older[-1][1] if older else None)
            if name is None:
                print(f"{bundle}: none stored, Conan builds it")
                continue
            print(f"{bundle}: {name}{'' if name == exact else ' (an older one)'}")
            gh("release", "download", RELEASE, "--pattern", name, "--dir", temporary)
            if not intact(Path(temporary) / name):
                print(f"::warning::{name} is corrupt, Conan builds {bundle}")
                (Path(temporary) / name).unlink()
                continue
            conan("cache", "restore", str(Path(temporary) / name))
            (Path(temporary) / name).unlink()
    return 0


def pack(platform: str, graphs: str, out: str) -> int:
    held = assets()
    Path(out).mkdir(parents=True, exist_ok=True)
    installed = {graph.stem for graph in Path(graphs).glob("*.json")}
    # After a configure that failed, what was not installed may only not have
    # been reached: the installs that went through are packed, nothing is
    # marked as never installed.
    configured = os.environ.get("PH_CI_CONFIGURED", "success") == "success"
    for bundle in bundles_for(os.environ.get("PH_CI_PLUGINS", "").split(";")):
        stem = asset_stem(platform, bundle)
        if configured and bundle not in installed and not stored(held, stem):
            print(f"{bundle}: not installed on {platform}")
            (Path(out) / f"{stem}.none").write_text(NONE)
    for graph in sorted(Path(graphs).glob("*.json")):
        bundle = graph.stem
        nodes = json.loads(graph.read_text())["graph"]["nodes"].values()
        built = [n["ref"] for n in nodes if n.get("binary") == "Build"]
        name = f"{asset_stem(platform, bundle)}.tgz"
        if name in held and not built:
            continue
        print(f"{bundle}: {name}" + (f" (built {len(built)})" if built else ""))
        listing = Path(out) / f"{bundle}.list.json"
        # ⚠️ One --graph-binaries per status: Conan takes "cache,build" for a
        # single status no package has, and lists recipes alone.
        listing.write_text(conan("list", f"--graph={graph}", "--graph-binaries=cache",
                                 "--graph-binaries=build", "--graph-binaries=download",
                                 "--graph-recipes=*", "--format=json"))
        held_binaries = [n for n in nodes if n.get("binary") in ("Cache", "Build", "Download")]
        if held_binaries and '"packages"' not in listing.read_text():
            raise SystemExit(f"{bundle}: Conan listed no packages for {graph}")
        conan("cache", "save", f"--list={listing}", f"--file={Path(out) / name}")
        listing.unlink()
    return 0


def publish(directory: str) -> int:
    # The same bundle from every job that packed it: one intact copy of each.
    files: dict[str, Path] = {}
    for path in sorted(p for p in Path(directory).rglob("*") if p.suffix in (".tgz", ".none")):
        if path.name in files:
            continue
        if path.suffix == ".tgz" and not intact(path):
            print(f"::warning::{path.parent.name}/{path.name} is corrupt")
            continue
        files[path.name] = path
    if not files:
        return 0
    if gh("release", "view", RELEASE, check=False).returncode != 0:
        gh("release", "create", RELEASE, "--prerelease", "--title", "CI dependencies",
           "--notes", "Conan packages CI builds with (tools/ci/deps.py). Not a release.")
    for path in files.values():
        print(f"Uploading {path.name}")
        if path.suffix == ".none" and path.stat().st_size == 0:
            path.write_text(NONE)
        gh("release", "upload", RELEASE, str(path), "--clobber")
    # Only the newest of each platform and bundle is ever restored.
    newest: dict[str, tuple[str, str]] = {}
    for name, created in sorted(assets().items(), key=lambda a: a[1]):
        prefix = name.rsplit("-", 1)[0]
        if prefix in newest:
            print(f"Deleting {newest[prefix][1]}")
            gh("release", "delete-asset", RELEASE, newest[prefix][1], "--yes")
        newest[prefix] = (created, name)
    return 0


def missing(matrix: str) -> int:
    """The plan's matrix narrowed to the plugin bundles no asset holds, one
    entry each: built apart, so none waits on the rest within a job's 6 hours."""
    held = assets()
    known = plugin_directories()
    include = []
    for entry in json.loads(matrix)["include"]:
        for plugin in filter(None, entry["plugins"].split(";")):
            directory = known[plugin][0]
            if not (directory / "conanfile.py").exists():
                continue
            if not stored(held, asset_stem(entry["platform"], bundle_name(directory))):
                include.append({**entry, "plugins": plugin,
                                "name": f"{entry['name']} {plugin}"})
    print(f"{len(include)} bundles to build", file=sys.stderr)
    write_outputs({"matrix": json.dumps({"include": include}),
                   "build": "true" if include else "false"})
    return 0


def ready(matrix: str) -> int:
    """The plan's matrix without the plugins whose packages are not stored
    (their dependency job failed): one plugin whose install fails would stop
    the configure of all the others."""
    held = assets()
    include = []
    for entry in json.loads(matrix)["include"]:
        kept = []
        for plugin in filter(None, entry["plugins"].split(";")):
            absent = [b for b in bundles_for([plugin]) if b not in ("root", "engine", "editor")
                      and not stored(held, asset_stem(entry["platform"], b))]
            if absent:
                print(f"::warning::{entry['platform']}: {plugin} left out, no packages "
                      f"for {', '.join(absent)}")
            else:
                kept.append(plugin)
        include.append({**entry, "plugins": ";".join(kept)})
    write_outputs({"matrix": json.dumps({"include": include}),
                   "build": "true" if include else "false"})
    return 0


def write_outputs(outputs: dict[str, str]) -> None:
    target = os.environ.get("GITHUB_OUTPUT")
    with open(target, "a", encoding="utf-8") if target else sys.stdout as handle:
        for key, value in outputs.items():
            handle.write(f"{key}={value}\n")


def main() -> int:
    commands = {"restore": (restore, 2), "pack": (pack, 3), "publish": (publish, 1),
                "missing": (missing, 1), "ready": (ready, 1)}
    if len(sys.argv) < 2 or sys.argv[1] not in commands:
        print(__doc__, file=sys.stderr)
        return 2
    command, count = commands[sys.argv[1]]
    if len(sys.argv) != 2 + count:
        print(__doc__, file=sys.stderr)
        return 2
    return command(*sys.argv[2:])


if __name__ == "__main__":
    sys.exit(main())
