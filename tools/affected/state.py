"""What the tests last passed with: a commit, the files that were not as in it,
what the build had made of them, and the programs that still have to pass."""

import json
import subprocess
from pathlib import Path


def git(root: Path, *args: str) -> bytes:
    return subprocess.run(["git", "-C", root, *args], check=True,
                          capture_output=True).stdout


class State:
    def __init__(self, root: Path, commit: str, others: dict[str, str | None] | None = None,
                 owed: list[str] | None = None, outputs: dict[str, str] | None = None):
        self.root, self.commit = root, commit
        self.others = others or {}  # path -> text, None where there was none
        self.owed = owed or []
        self.outputs = outputs or {}  # by path, their hashes

    @staticmethod
    def load(root: Path, file: Path) -> "State | None":
        try:
            data = json.loads(file.read_text(encoding="utf-8"))
            try:
                git(root, "cat-file", "-e", data["commit"])
            except subprocess.CalledProcessError:  # CI's checkout has but one
                git(root, "fetch", "--quiet", "--depth", "1", "origin", data["commit"])
        except (OSError, ValueError, subprocess.CalledProcessError):
            return None
        return State(root, data["commit"], data["others"], data["owed"], data["outputs"])

    def save(self, file: Path) -> None:
        file.parent.mkdir(parents=True, exist_ok=True)
        part = file.with_suffix(".part")
        part.write_text(json.dumps({"commit": self.commit, "others": self.others,
                                    "owed": self.owed, "outputs": self.outputs}),
                        encoding="utf-8")
        part.replace(file)

    @staticmethod
    def of_now(root: Path) -> "State":
        commit = git(root, "rev-parse", "HEAD").decode().strip()
        return State(root, commit, {f: now(root, f) for f in _unlike(root, commit)})

    def before(self, path: str) -> str | None:
        if path in self.others:
            return self.others[path]
        try:
            return git(self.root, "show", f"{self.commit}:{path}").decode(
                "utf-8", "surrogateescape")
        except subprocess.CalledProcessError:
            return None

    def changed(self) -> list[str]:
        paths = _unlike(self.root, self.commit) | set(self.others)
        return sorted(p for p in paths if self.before(p) != now(self.root, p))


def now(root: Path, path: str) -> str | None:
    file = root / path
    if file.is_dir():  # a submodule
        return git(file, "rev-parse", "HEAD").decode()
    try:
        return file.read_bytes().decode("utf-8", "surrogateescape")
    except OSError:
        return None


def _unlike(root: Path, commit: str) -> set[str]:
    listed = (git(root, "diff", "--name-only", "--no-renames", "-z", commit) +
              git(root, "ls-files", "--others", "--exclude-standard", "-z"))
    return {p.decode() for p in listed.split(b"\0") if p}
