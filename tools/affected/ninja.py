"""What a build tree makes of what, read from its build.ninja and .ninja_deps.

Paths are relative to the repository, those of the build tree too
("build/bin/libPhEngine.so"); what lies outside of it is left out.
"""

import hashlib
import os
import subprocess
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def split_paths(text: str) -> list[str]:
    """A line of build.ninja into its words: "$ " and "$:" are part of one."""
    if "$" not in text:
        return text.replace(":", " : ").split()
    words, word, i = [], "", 0
    while i < len(text):
        c = text[i]
        if c == "$" and i + 1 < len(text):
            word += text[i + 1]
            i += 2
            continue
        if c in " :" or c == "\n":
            if word:
                words.append(word)
            word = ""
            if c == ":":
                words.append(":")
        else:
            word += c
        i += 1
    if word:
        words.append(word)
    return words


class Graph:
    def __init__(self, root: Path, build: Path):
        self.root = str(root)
        self.build = str(build)
        self.uses: dict[str, set[str]] = defaultdict(set)  # file -> made of it
        self.made_of: dict[str, list[str]] = {}  # output -> explicit inputs
        self._paths: dict[str, str | None] = {}
        self._read_rules(build / "build.ninja")
        self._read_deps()

    def _path(self, word: str) -> str | None:
        if word not in self._paths:
            path = os.path.normpath(os.path.join(self.build, word))
            inside = path.startswith(self.root + os.sep)
            self._paths[word] = path[len(self.root) + 1:] if inside else None
        return self._paths[word]

    def _read_rules(self, file: Path) -> None:
        with open(file, encoding="utf-8") as lines:
            for line in lines:
                if not line.startswith("build "):
                    continue
                line = line.replace("${cmake_ninja_workdir}", self.build + "/")
                words = split_paths(line[len("build "):])
                colon = words.index(":")
                if words[colon + 1] == "phony":
                    # A name for others; nothing is made of files through it.
                    continue
                outputs = [p for w in words[:colon] if w != "|"
                           if (p := self._path(w))]
                explicit, inputs, implicit = [], [], False
                for word in words[colon + 2:]:
                    if word in ("||", "|@"):  # only the order
                        break
                    if word == "|":
                        implicit = True
                    elif path := self._path(word):
                        inputs.append(path)
                        if not implicit:
                            explicit.append(path)
                for output in outputs:
                    self.made_of[output] = explicit
                    for path in inputs:
                        self.uses[path].add(output)

    def _read_deps(self) -> None:
        text = subprocess.run(["ninja", "-C", self.build, "-t", "deps"], check=True,
                              capture_output=True, text=True).stdout
        output = None
        for line in text.splitlines():
            if not line:
                continue
            if line[0] != " ":
                output = self._path(line.split(": #deps", 1)[0])
            elif output and (path := self._path(line.strip())):
                self.uses[path].add(output)

    def hashes(self) -> dict[str, str]:
        """Of the objects, and of what lies beside the programs. Not of what is
        linked: that differs as soon as a library it uses has a function more."""
        beside = f"{os.path.relpath(self.build, self.root)}/bin/"
        wanted = [p for p, made_of in self.made_of.items() if p.endswith(".o") or
                  (p.startswith(beside) and not any(m.endswith(".o") for m in made_of))]

        def digest(path: str) -> str:
            try:
                with open(os.path.join(self.root, path), "rb") as file:
                    return hashlib.file_digest(file, "blake2b").hexdigest()[:16]
            except (FileNotFoundError, IsADirectoryError):
                return ""

        with ThreadPoolExecutor() as pool:
            return dict(zip(wanted, pool.map(digest, wanted)))
