#!/usr/bin/env python3
"""Fetches the SDKs the planned plugins need and CI may not hand out.

    tools/ci/sdk.py fetch <platform> "<plugins>" <folder>

A plugin that needs one says so in its plugin.toml, and where CI gets it:

    [build]
    requires = ["sdk:DECKLINK_SDK_DIR"]

    [build.sdk.DECKLINK_SDK_DIR]
    secret = "DECKLINK_SDK_URL"   # https://<user>:<token>@host/path.git
    commit = "<sha>"
    linux = "Linux/include"       # the folders a platform builds from
    windows = "Win/include"
    macos = "Mac/include"

A platform's key is its name (linux-x64) or its system's (linux). Its value
is the folders, or a table that also names its own secret and commit (an SDK
with a repository for each system):

    [build.sdk.NDI_SDK_DIR.linux-x64]
    secret = "NDI_SDK_LINUX_URL"
    commit = "<sha>"
    folders = ["include", "lib/x86_64-linux-gnu", "licenses"]

The repository is private and named only in the secret, so a public log or
checkout says nothing of it. Only the platform's folders are fetched, Git LFS
files included, into a folder outside the workspace: nothing of an SDK may
reach an artifact, the ci-deps release or the cache, all of which anyone can
read. The variable is written to $GITHUB_ENV (the plugin's Find module reads
it), or printed.

tools/ci/plan.py --secrets leaves a plugin out where the run has not its secret.
⚠️ A workflow sees only the secrets it names: a new one goes everywhere the
others are in .github/workflows (passed on, declared, and in SECRETS).
"""

import argparse
import base64
import os
import subprocess
import sys
import tomllib
import urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(build: dict, name: str, platform: str) -> dict | None:
    """Where CI gets the SDK `name` for this platform: secret, commit and
    folders. None when the plugin does not say (an SDK CI does not have)."""
    entry = build.get("sdk", {}).get(name)
    if entry is None:
        return None
    system = platform.split("-")[0]
    value = entry.get(platform, entry.get(system))
    if value is None:
        return None
    found = {k: v for k, v in entry.items() if k in ("secret", "commit")}
    found.update(value if isinstance(value, dict) else {"folders": value})
    if isinstance(found.get("folders"), str):
        found["folders"] = [found["folders"]]
    return found


def needs(build: dict) -> list[str]:
    """The SDKs CI fetches for a plugin. One with no [build.sdk.<name>] is
    not CI's: the plugin's Find module goes without it (ci = "manual")."""
    return [n.removeprefix("sdk:") for n in build.get("requires", [])
            if n.startswith("sdk:") and n.removeprefix("sdk:") in build.get("sdk", {})]


def secrets(build: dict, platform: str) -> set[str | None]:
    """The secrets a plugin needs on this platform; None where CI has no
    source for one of its SDKs there."""
    return {(source(build, name, platform) or {}).get("secret") for name in needs(build)}


def required(plugins: list[str], platform: str) -> dict[str, dict]:
    """Variable -> where CI gets it, for the SDKs these plugins need here."""
    sdks = {}
    for manifest in sorted((ROOT / "plugins").glob("*/plugin.toml")):
        data = tomllib.loads(manifest.read_text())
        if data["plugin"]["id"] not in plugins:
            continue
        build = data.get("build", {})
        for name in needs(build):
            found = source(build, name, platform)
            if found is None:
                raise SystemExit(f"{manifest}: no [build.sdk.{name}] for {platform}")
            sdks[name] = found
    return sdks


def git(folder: Path, *args: str, env: dict[str, str]) -> None:
    if subprocess.run(["git", "-C", str(folder), *args], env=env).returncode:
        raise SystemExit(f"git {args[0]} failed in {folder.name}: a token the host "
                         "refuses, or a commit it does not have")


def fetch(name: str, source: dict, into: Path) -> Path:
    secret = source["secret"]
    url = os.environ.get(secret, "")
    if not url:
        raise SystemExit(f"{name}: the secret {secret} is not set")
    parts = urllib.parse.urlsplit(url)
    if parts.scheme != "https" or not parts.password:
        raise SystemExit(f"{secret}: not an https URL with a token as its password")

    # The token goes in a header from the environment: on a command line, in
    # .git/config or in git's messages a URL with it would outlive the step.
    user = urllib.parse.unquote(parts.username or "oauth2")
    token = urllib.parse.unquote(parts.password)
    header = base64.b64encode(f"{user}:{token}".encode()).decode()
    plain = urllib.parse.urlunsplit(parts._replace(netloc=parts.hostname))
    # GitHub hides the secret as written, not what is made from it; git's
    # messages name the repository, which the public log must not.
    for value in (token, header, plain, parts.path.strip("/")):
        print(f"::add-mask::{value}")
    config = {
        "http.extraHeader": f"Authorization: Basic {header}",
        # No credential helper: a refused token fails here, not with someone else's.
        "credential.helper": "",
        # Git LFS reads the header from git's configuration too. Required: a
        # checkout without git-lfs would leave pointers where the libraries go.
        "filter.lfs.process": "git-lfs filter-process",
        "filter.lfs.required": "true",
    }
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0", "GIT_CONFIG_COUNT": str(len(config))}
    for index, (key, value) in enumerate(config.items()):
        env[f"GIT_CONFIG_KEY_{index}"] = key
        env[f"GIT_CONFIG_VALUE_{index}"] = value

    folders = source["folders"]
    folder = into / name
    folder.mkdir(parents=True, exist_ok=False)
    git(folder, "init", "-q", env=env)
    git(folder, "remote", "add", "origin", plain, env=env)
    # Not cone mode, which takes the files at the top too (the SDK's PDFs).
    git(folder, "sparse-checkout", "set", "--no-cone", *(f"/{f}/" for f in folders), env=env)
    # Blobs only for the sparse folders, fetched by the checkout.
    git(folder, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin",
        source["commit"], env=env)
    git(folder, "checkout", "-q", "FETCH_HEAD", env=env)
    for path in folders:
        if not (folder / path).is_dir() or not any((folder / path).iterdir()):
            raise SystemExit(f"{name}: {path} is empty at {source['commit']}")
    print(f"{name}: {', '.join(folders)} at {source['commit'][:12]}")
    return folder


def main() -> int:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    command = sub.add_parser("fetch")
    command.add_argument("platform")
    command.add_argument("plugins", help='"A;B" or "A B"')
    command.add_argument("folder", type=Path)
    args = parser.parse_args()

    plugins = args.plugins.replace(";", " ").split()
    lines = []
    for name, found in required(plugins, args.platform).items():
        folder = fetch(name, found, args.folder.resolve())
        # Forward slashes: CMake reads the variable as a path on Windows too.
        lines.append(f"{name}={folder.as_posix()}\n")

    target = os.environ.get("GITHUB_ENV")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.writelines(lines)
    else:
        sys.stdout.writelines(lines)
    return 0


if __name__ == "__main__":
    sys.exit(main())
