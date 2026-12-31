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
import time
import tomllib
import zipfile
from datetime import datetime, timezone
from pathlib import Path

NIGHTLY = "nightly"
INDEX_FILES = ("SHA256SUMS", "plugins.json")
# Package names end in -<platform>.<kind> (cmake/PhPackage.cmake), but a .deb
# is named as every .deb is: phantomstudio_<version>_<architecture>.deb.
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
DEBIAN_ARCHITECTURES = {"linux-x64": "amd64", "linux-arm64": "arm64"}


def gh(*args: str, check: bool = True, attempts: int = 1) -> subprocess.CompletedProcess:
    """GitHub answers a request in some hundreds with a 5xx: what may be asked
    twice gets more attempts."""
    for attempt in range(1, attempts + 1):
        result = subprocess.run(["gh", *args], capture_output=True, text=True)
        if result.returncode == 0 or "not found" in result.stderr:
            break
        if attempt < attempts:
            time.sleep(5 * attempt)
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


def is_package(name: str, platform: str, suffix: str) -> bool:
    if suffix == ".deb":
        architecture = DEBIAN_ARCHITECTURES.get(platform)
        return architecture is not None and name.endswith(f"_{architecture}.deb")
    return name.endswith(f"-{platform}{suffix}")


def downloads(folder: Path, tag: str) -> str:
    """The application's packages as links: among hundreds of plugins on the
    release page they are hard to find."""
    rows = []
    for platform, label in PLATFORMS.items():
        links = [
            f"[{kind}]({download_url(tag, path.name)})"
            for path in handed_out(folder)
            for suffix, kind in KINDS.items()
            if is_package(path.name, platform, suffix)
        ]
        if links:
            rows.append(f"| {label} | {' · '.join(links)} |\n")
    if not rows:
        return ""
    return "## Download Phantom Studio\n\n| Platform | Download |\n|---|---|\n" + "".join(rows) + "\n"


def install_notes(repository: str, built: str) -> str:
    """What every release says under the downloads: how to run an unsigned
    build, and where the plugins are."""
    return (
        "Unsigned: on macOS run `xattr -dr com.apple.quarantine "
        '"/Applications/Phantom Studio.app"` once, and on Windows let '
        "SmartScreen run it (More info > Run anyway).\n\n"
        "No plugin is in the application: each comes as a .phplugin (a zip). "
        f"Settings > Plugins lists the ones built with {built} "
        "and installs them, or takes a downloaded .phplugin. "
        "SHA256SUMS lists every file; each is "
        f"attested (`gh attestation verify <file> -R {repository}`).\n\n"
    )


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
        gh("release", "upload", tag, "--clobber", *paths[start : start + 10], attempts=4)


def nightly(folder: Path) -> None:
    repository = os.environ["GH_REPO"]
    commit = os.environ.get("GITHUB_SHA") or git("rev-parse", "HEAD")

    moved = gh("api", "-X", "PATCH", f"repos/{repository}/git/refs/tags/{NIGHTLY}",
               "-f", f"sha={commit}", "-F", "force=true", check=False)
    if moved.returncode != 0:
        gh("api", "-X", "POST", f"repos/{repository}/git/refs",
           "-f", f"ref=refs/tags/{NIGHTLY}", "-f", f"sha={commit}")

    built = datetime.now(timezone.utc).strftime("%Y-%m-%d")
    notes = (
        downloads(folder, NIGHTLY)
        + f"Built {built} from {commit[:10]}. Replaced every night main has moved: "
        "for trying what is coming, not for keeping.\n\n"
        + install_notes(repository, "this night's application")
    ).rstrip() + "\n"
    if gh("release", "view", NIGHTLY, check=False, attempts=4).returncode != 0:
        gh("release", "create", NIGHTLY, "--prerelease", "--title", "Nightly",
           "--verify-tag", "--notes", notes)

    upload(NIGHTLY, folder)

    names = {path.name for path in folder.iterdir() if path.is_file()}
    assets = json.loads(gh("release", "view", NIGHTLY, "--json", "assets", attempts=4).stdout)
    for asset in assets["assets"]:
        if asset["name"] not in names:
            print(f"Deleting {asset['name']}")
            if gh("release", "delete-asset", NIGHTLY, asset["name"], "--yes",
                  check=False, attempts=3).returncode != 0:
                print(f"::warning::{asset['name']} was not deleted")

    gh("release", "edit", NIGHTLY, "--prerelease", "--title", f"Nightly {built}",
       "--notes", notes, attempts=4)


def version_key(tag: str) -> tuple:
    """v1.2.3 after v1.2.3-rc.1, which git's version sort does not know."""
    number, _, suffix = tag.removeprefix("v").partition("-")
    parts = tuple(int(part) for part in number.split("."))
    return parts + ((1,) if not suffix else (0, suffix))


def previous_version(tag: str) -> str | None:
    """The version this one follows: a release follows the last release, a
    prerelease whatever came last."""
    tags = [
        t for t in git("tag", "--list", "v*").splitlines()
        if re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?", t)
    ]
    if "-" not in tag:
        tags = [t for t in tags if "-" not in t]
    earlier = [t for t in tags if version_key(t) < version_key(tag)]
    return max(earlier, key=version_key, default=None)


def changelog(tag: str) -> str:
    """A link to the commits rather than a list of them: GitHub shows them
    better than a page of subjects would."""
    base = f"https://github.com/{os.environ['GH_REPO']}"
    since = previous_version(tag)
    if since:
        return f"**Full changelog**: [{since}...{tag}]({base}/compare/{since}...{tag})\n"
    return f"**Full changelog**: [{tag}]({base}/commits/{tag})\n"


def draft(folder: Path, tag: str) -> None:
    arguments = ["release", "create", tag, "--draft", "--verify-tag",
                 "--title", tag, "--notes",
                 downloads(folder, tag)
                 + install_notes(os.environ["GH_REPO"], "this version")
                 + changelog(tag)]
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
