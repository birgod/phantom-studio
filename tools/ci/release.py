#!/usr/bin/env python3
"""Hands out what dist.yml packaged, as a GitHub release.

    tools/ci/release.py index <dir> --tag <tag>   SHA256SUMS and plugins.json beside the files
    tools/ci/release.py nightly <dir>             replace the "nightly" prerelease with them
    tools/ci/release.py draft <dir> --tag <tag>   a draft release of a version tag, for a
                                                  person to read and publish

The nightly is one release that every night replaces: its tag moves to the
commit built, its files are uploaded over the last night's, and what that
night had and this one has not (a plugin left out) is deleted.

gh does the talking (GH_TOKEN, GH_REPO).
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tomllib
import zipfile
from datetime import datetime, timezone
from pathlib import Path

NIGHTLY = "nightly"
INDEX_FILES = ("SHA256SUMS", "plugins.json")
# Package names end in -<platform>.<kind> (cmake/PhPackage.cmake).
PLATFORMS = {
    "windows-x64": "Windows x64",
    "macos-arm64": "macOS (Apple silicon)",
    "linux-x64": "Linux x64",
    "linux-arm64": "Linux arm64",
}
KINDS = {
    ".exe": "Installer",
    ".zip": "Zip (runs from anywhere)",
    ".dmg": "Disk image",
    ".tar.gz": "Tarball",
    ".deb": "Debian package",
}


def gh(*args: str, check: bool = True) -> subprocess.CompletedProcess:
    result = subprocess.run(["gh", *args], capture_output=True, text=True)
    if check and result.returncode != 0:
        sys.stderr.write(result.stderr)
        result.check_returncode()
    return result


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args], capture_output=True, text=True, check=True
    ).stdout.strip()


def handed_out(folder: Path) -> list[Path]:
    return sorted(
        path
        for path in folder.iterdir()
        if path.is_file() and path.name not in INDEX_FILES
    )


def download_url(tag: str, name: str) -> str:
    return f"https://github.com/{os.environ['GH_REPO']}/releases/download/{tag}/{name}"


def downloads(folder: Path, tag: str) -> str:
    """The application's packages as links: among hundreds of plugins on the
    release page they are hard to find."""
    rows = []
    for platform, label in PLATFORMS.items():
        links = [
            f"[{kind}]({download_url(tag, path.name)})"
            for path in handed_out(folder)
            for suffix, kind in KINDS.items()
            if path.name.endswith(f"-{platform}{suffix}")
        ]
        if links:
            rows.append(f"| {label} | {' · '.join(links)} |\n")
    if not rows:
        return ""
    return "## Download Phantom Studio\n\n| Platform | Download |\n|---|---|\n" + "".join(rows) + "\n"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def plugin_manifest(path: Path) -> dict:
    """A .phplugin holds <Id>/plugin.toml (tools/plugin/package.py)."""
    with zipfile.ZipFile(path) as archive:
        names = [n for n in archive.namelist() if n.count("/") == 1]
        manifest = next(n for n in names if n.endswith("/plugin.toml"))
        return tomllib.loads(archive.read(manifest).decode())


def index(folder: Path, tag: str) -> None:
    # What the editor compares its own build with: a nightly's plugins are
    # built against that night's engine.
    commit = os.environ.get("GITHUB_SHA") or git("rev-parse", "HEAD")
    files = handed_out(folder)
    sums = {path.name: sha256(path) for path in files}
    (folder / "SHA256SUMS").write_text(
        "".join(f"{sums[name]}  {name}\n" for name in sorted(sums))
    )

    plugins = []
    for path in files:
        if path.suffix != ".phplugin":
            continue
        manifest = plugin_manifest(path)
        plugin = manifest["plugin"]
        platforms = sorted(
            entry["platform"]
            for entry in manifest.get("library", [])
            if "platform" in entry
        )
        plugins.append(
            {
                "id": plugin["id"],
                "name": plugin.get("name", plugin["id"]),
                "version": plugin.get("version", "0.0.0"),
                "description": plugin.get("description", ""),
                "category": plugin.get("category", ""),
                "platforms": platforms,
                "file": path.name,
                "url": download_url(tag, path.name),
                "size": path.stat().st_size,
                "sha256": sums[path.name],
            }
        )
    (folder / "plugins.json").write_text(
        json.dumps({"tag": tag, "commit": commit, "plugins": plugins}, indent=2)
        + "\n"
    )
    print(f"{len(files)} files, {len(plugins)} plugins")


def upload(tag: str, folder: Path) -> None:
    # A few at a time: one call for hundreds of files gives up on the first
    # network error, and all before it are lost to the retry.
    paths = [str(path) for path in sorted(folder.iterdir()) if path.is_file()]
    for start in range(0, len(paths), 10):
        for attempt in range(3):
            if gh("release", "upload", tag, "--clobber", *paths[start : start + 10],
                  check=attempt == 2).returncode == 0:
                break


def nightly(folder: Path) -> None:
    repository = os.environ["GH_REPO"]
    commit = os.environ.get("GITHUB_SHA") or git("rev-parse", "HEAD")

    moved = gh("api", "-X", "PATCH", f"repos/{repository}/git/refs/tags/{NIGHTLY}",
               "-f", f"sha={commit}", "-F", "force=true", check=False)
    if moved.returncode != 0:
        gh("api", "-X", "POST", f"repos/{repository}/git/refs",
           "-f", f"ref=refs/tags/{NIGHTLY}", "-f", f"sha={commit}")

    built = datetime.now(timezone.utc).strftime("%Y-%m-%d")
    notes = downloads(folder, NIGHTLY) + (
        f"Built {built} from {commit[:10]}. Replaced every night main has moved: "
        "for trying what is coming, not for keeping.\n\n"
        "Unsigned: on macOS run `xattr -dr com.apple.quarantine "
        '"/Applications/Phantom Studio.app"` once, and on Windows let '
        "SmartScreen run it (More info > Run anyway).\n\n"
        "No plugin is in the application: each comes as a .phplugin (a zip). "
        "Settings > Plugins lists the ones built with this night's application "
        "and installs them, or takes a downloaded .phplugin. "
        "SHA256SUMS lists every file; each is "
        "attested (`gh attestation verify <file> -R " + repository + "`)."
    )
    if gh("release", "view", NIGHTLY, check=False).returncode != 0:
        gh("release", "create", NIGHTLY, "--prerelease", "--title", "Nightly",
           "--verify-tag", "--notes", notes)

    upload(NIGHTLY, folder)

    names = {path.name for path in folder.iterdir() if path.is_file()}
    assets = json.loads(gh("release", "view", NIGHTLY, "--json", "assets").stdout)
    for asset in assets["assets"]:
        if asset["name"] not in names:
            print(f"Deleting {asset['name']}")
            gh("release", "delete-asset", NIGHTLY, asset["name"], "--yes")

    gh("release", "edit", NIGHTLY, "--prerelease", "--title", f"Nightly {built}",
       "--notes", notes)


def release_notes(tag: str) -> str:
    """The commits since the last version tag, by the kind their subject names."""
    tags = [
        t for t in git("tag", "--list", "v*", "--sort=-version:refname").splitlines()
        if t != tag
    ]
    since = f"{tags[0]}..{tag}" if tags else tag
    groups = {"feat": "Features", "fix": "Fixes"}
    sections: dict[str, list[str]] = {title: [] for title in groups.values()}
    sections["Other"] = []
    for line in git("log", "--format=%s", "--no-merges", since).splitlines():
        kind = re.match(r"^(\w+)(\([^)]*\))?!?:", line)
        title = groups.get(kind.group(1), "Other") if kind else "Other"
        sections[title].append(f"- {line}")
    body = "".join(
        f"## {title}\n\n" + "\n".join(lines) + "\n\n"
        for title, lines in sections.items()
        if lines
    )
    return (tags and f"Changes since {tags[0]}.\n\n" or "") + body


def draft(folder: Path, tag: str) -> None:
    arguments = ["release", "create", tag, "--draft", "--verify-tag",
                 "--title", tag, "--notes", downloads(folder, tag) + release_notes(tag)]
    if "-" in tag:
        arguments.append("--prerelease")
    gh(*arguments)
    upload(tag, folder)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["index", "nightly", "draft"])
    parser.add_argument("folder", type=Path)
    parser.add_argument("--tag")
    args = parser.parse_args()
    if args.command in ("index", "draft") and not args.tag:
        parser.error(f"{args.command} needs --tag")
    if args.command == "index":
        index(args.folder, args.tag)
    elif args.command == "nightly":
        nightly(args.folder)
    else:
        draft(args.folder, args.tag)
    return 0


if __name__ == "__main__":
    sys.exit(main())
