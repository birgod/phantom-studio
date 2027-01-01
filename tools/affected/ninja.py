"""What a build tree makes of what, read from its build.ninja and .ninja_deps.

Paths are relative to the repository, those of the build tree too
("build/bin/libPhEngine.so"), with slashes on Windows too; what lies outside of
it is left out.
"""

import hashlib
import posixpath
import re
import subprocess
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


OBJECTS = (".o", ".obj")
ABSOLUTE = re.compile(r"/|[A-Za-z]:/")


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


def undated(data: bytes) -> bytes:
    """An object of MSVC's without the time it was made at, in its header."""
    at = 8 if data[:4] == b"\0\0\xff\xff" else 4  # /bigobj, or as ever
    return data[:at] + bytes(4) + data[at + 4:]


class Graph:
    def __init__(self, root: Path, build: Path):
        self.root = str(root).replace("\\", "/")
        self.build = str(build).replace("\\", "/")
        self.uses: dict[str, set[str]] = defaultdict(set)  # file -> made of it
        self.made_of: dict[str, list[str]] = {}  # output -> explicit inputs
        # output -> all its step makes: a .dll comes with the .lib to link.
        self.beside: dict[str, list[str]] = {}
        self._paths: dict[str, str | None] = {}
        self._read_rules(build / "build.ninja")
        self._read_deps()

    def _path(self, word: str) -> str | None:
        if word not in self._paths:
            path = word.replace("\\", "/")
            if not ABSOLUTE.match(path):
                path = f"{self.build}/{path}"
            path = posixpath.normpath(path)
            # A drive's letter comes in either case.
            inside = (path[:1].lower() == self.root[:1].lower() and
                      path[1:].startswith(self.root[1:] + "/"))
            self._paths[word] = path[len(self.root) + 1:] if inside else None
        return self._paths[word]

    def _read_rules(self, file: Path) -> None:
        workdir = re.sub(r"([$ :])", r"$\1", self.build) + "/"
        with open(file, encoding="utf-8") as lines:
            for line in lines:
                if not line.startswith("build "):
                    continue
                line = line.replace("${cmake_ninja_workdir}", workdir)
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
                    self.beside[output] = outputs
                    for path in inputs:
                        self.uses[path].add(output)

    def _ninja(self) -> str:
        """The one the tree is built with, which need not be in the PATH."""
        with open(f"{self.build}/CMakeCache.txt", encoding="utf-8") as lines:
            for line in lines:
                if line.startswith("CMAKE_MAKE_PROGRAM:"):
                    return line.partition("=")[2].strip()
        return "ninja"

    def _read_deps(self) -> None:
        text = subprocess.run([self._ninja(), "-C", self.build, "-t", "deps"],
                              check=True, capture_output=True, text=True,
                              encoding="utf-8").stdout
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
        beside = f"{self.build[len(self.root) + 1:]}/bin/"
        wanted = [p for p, made_of in self.made_of.items() if p.endswith(OBJECTS) or
                  (p.startswith(beside) and not any(m.endswith(OBJECTS) for m in made_of))]

        def digest(path: str) -> str:
            try:
                with open(f"{self.root}/{path}", "rb") as file:
                    if not path.endswith(".obj"):
                        return hashlib.file_digest(file, "blake2b").hexdigest()[:16]
                    return hashlib.blake2b(undated(file.read())).hexdigest()[:16]
            except (FileNotFoundError, IsADirectoryError, PermissionError):
                return ""  # a folder (on Windows opening one is not permitted)

        with ThreadPoolExecutor() as pool:
            return dict(zip(wanted, pool.map(digest, wanted)))
