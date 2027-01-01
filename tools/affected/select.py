"""The test programs a change can affect.

What counts is what the build made of the change: an object, a plugin, a shader
or a test program that came out as it was before had nothing in it that
mattered. Of what did change, from what is known for sure to what is a guess:

- The objects of a test program itself, and the files a program opens (plugins, shaders,
  data), by the record.
- A function of the engine or the editor: the programs that ran it.
- What changed there outside of any function, or by a header: the programs that
  use the file. One does if it runs something there beside what starting the
  engine does.
- What a type says of itself (its registration): those too, and the tests of
  all the registered types (WHOLE).

What there only is more of (a function, a member) does nothing before it is
used, and what uses it changed as well.

The record is Linux's, and read for the other platforms by plain().

So it can miss one, as when a test of one module fails from how another starts.
Run them all before a release.
"""

import difflib
import gzip
import json
import os
import re
from collections import Counter
from collections.abc import Callable
from pathlib import Path

from .cpp import (declaration_places, is_same, only_declares_more,
                  without_comments)
from .ninja import OBJECTS, Graph
from .tests import Program

LIBRARIES = ("PhEngine.module", "PhEditor.module")
SOURCES = ("engine/src/", "editor/src/")
STAMP = "PhBuildStamp.hpp"  # the commit, in the engine's version
CODE = (".cpp", ".hpp", ".h", ".c", ".mm", ".hlsl", ".hlsli", ".md", "CMakeLists.txt",
        "conanfile.py")
WHOLE = ("engine/test/reflection/", "engine/test/scripting/")
MODULES = (".so", ".dylib", ".dll")
PLUGIN = re.compile(r"/bin/plugins/[^/]+/bin/[^/]+/Phantom[^/]*\.module$")
PLATFORM = re.compile(r"/bin/(linux|macos|windows)-[a-z0-9]+/")


def plain(path: str) -> str:
    """One name for what each platform calls its own."""
    path = PLATFORM.sub("/bin/*/", path)
    stem, _, suffix = path.rpartition(".")
    if suffix in ("spv", "dxil", "msl"):
        return f"{stem}.shader"
    if suffix == "exe":
        return stem
    if path.endswith(MODULES):
        folder, slash, name = stem.rpartition("/")
        return f"{folder}{slash}{name.removeprefix('lib')}.module"
    return path


class Record:
    """What tools/affected/record.py measured. Programs are bits of a number."""

    def __init__(self, data: dict):
        self.programs = [plain(p) for p in data["programs"]]
        self.unmeasured = {plain(p) for p in data["unmeasured"]}
        self.opened = {plain(p): int(b, 16) for p, b in data["opened"].items()}
        self.sources = data["sources"]
        for source in self.sources.values():
            source["functions"] = [(a, b, bool(loads), int(bits, 16))
                                   for a, b, loads, bits in source["functions"]]
        # The programs that start the engine, which loads every plugin.
        loaded = Counter()
        for path, bits in self.opened.items():
            if PLUGIN.search(path):
                loaded.update(i for i in range(len(self.programs)) if bits >> i & 1)
        most = max(loaded.values(), default=0) / 2
        self.starting = sum(1 << i for i, count in loaded.items()
                            if count > max(1, most))

    @staticmethod
    def load(file: Path) -> "Record":
        with gzip.open(file, "rt", encoding="utf-8") as text:
            return Record(json.load(text))

    def names(self, bits: int) -> set[str]:
        return {n for i, n in enumerate(self.programs) if bits >> i & 1}

    def users_near(self, source: str) -> set[str]:
        """For one it does not know: what uses the others of its folder."""
        folder = os.path.dirname(source)
        while folder:
            if found := set().union(*(self.users(s) for s in self.sources
                                      if s.startswith(f"{folder}/"))):
                return found
            folder = os.path.dirname(folder)
        return set(self.programs)

    def users(self, source: str) -> set[str]:
        bits = 0
        start = self.starting.bit_count()
        for _, _, loads, ran in self.sources[source]["functions"]:
            if not loads and not (ran & self.starting).bit_count() > 0.75 * start > 0:
                bits |= ran
        return self.names(bits)


class Selection:
    """`before` gives a file's text as the tests last passed with it, `now` as
    it is; None where there is none."""

    def __init__(self, graph: Graph, record: Record,
                 programs: dict[str, Program], before: Callable[[str], str | None],
                 now: Callable[[str], str | None]):
        self.graph, self.record, self.programs = graph, record, programs
        self.before, self.now = before, now
        self.build = graph.build[len(graph.root) + 1:]
        self.why: dict[str, str] = {}  # program -> the first reason
        self.homes = {name: self._home(name, program)
                      for name, program in programs.items()}
        self.real = {plain(name): name for name in programs}

    def check(self) -> None:
        """That the build tree was understood: what was not would select nothing."""
        for name in self.programs:
            if name.startswith(f"{self.build}/") and name not in self.graph.made_of:
                raise RuntimeError(f"nothing is known to make {name}")
        made = {plain(path) for path in self.graph.made_of}
        for library in LIBRARIES:
            if f"{self.build}/bin/{library}" not in made:
                raise RuntimeError(f"nothing is known to make {library}")
        if not any(path.endswith(OBJECTS)
                   for path in self.graph.uses.get("engine/src/core/PhObject.hpp", ())):
            raise RuntimeError("no object is known to use PhObject.hpp")

    def _home(self, name: str, program: Program) -> str:
        """The folder of its test."""
        if folder := self._folder(name):
            return folder
        for argument in program.command[1:]:
            path = argument.replace("\\", "/")
            if path.startswith(f"{self.graph.root}/"):
                return os.path.dirname(path[len(self.graph.root) + 1:]) + "/"
        return ""

    def _folder(self, output: str) -> str:
        """The one whose CMakeLists.txt has the target of a linked file."""
        for made in self.graph.made_of.get(output, []):
            head, found, _ = made.partition("/CMakeFiles/")
            if found:
                return head[len(self.build) + 1:] + "/"
        return ""

    def add(self, programs, why: str) -> None:
        for program in programs:
            if name := self.real.get(plain(program)):
                self.why.setdefault(name, why)

    def add_in(self, folders, why: str) -> None:
        self.add([p for p, home in self.homes.items()
                  if home.startswith(tuple(folders))], why)

    def select(self, files: list[str], outputs: list[str]) -> dict[str, str]:
        """By the changed files of the repository and those the build made."""
        for file in files:
            self._file(file)
        changed = set(files)
        for output in outputs:
            self._output(output, changed)
        return self.why

    def _file(self, file: str) -> None:
        """What reads it as it lies there. What is built of it is an output."""
        opened = self.record.opened
        bits = opened.get(file, 0)
        if self.before(file) is None or self.now(file) is None:
            bits |= opened.get(os.path.dirname(file), 0)
        # A folder copied beside the programs as it is (templates/).
        bits |= opened.get(f"{self.build}/bin/{file}", 0)
        self.add(self.record.names(bits), f"opens {file}")
        # Other libraries, in what is linked.
        if "conan/" in file or file.endswith("conanfile.py"):
            self._libraries(file)
        if bits or file.endswith(CODE):
            return
        if file.startswith("plugins/"):
            self.add_in(["/".join(file.split("/")[:2]) + "/"], f"of the plugin of {file}")
        elif "/test/" in file:
            self.add_in([os.path.dirname(file) + "/"], f"beside {file}")

    def _libraries(self, file: str) -> None:
        plugin = "/".join(file.split("/")[:2]) + "/"
        if not file.startswith("plugins/Phantom"):
            self.add_in(["plugins/" if file.startswith("plugins/") else ""], file)
            return
        self.add_in([plugin], file)
        for output in self.graph.made_of:
            if output.endswith(MODULES) and self._folder(output) == plugin:
                self._open(output)

    def _output(self, output: str, changed: set[str]) -> None:
        if not output.endswith(OBJECTS):
            self._open(output)
            return
        if "/cmake_pch." in output:  # MSVC links it: what is in it is used elsewhere
            return
        left, seen = [output], {output}
        while left:
            path = left.pop()
            for made in self.graph.uses.get(path, ()):
                if made in seen:
                    continue
                seen.add(made)
                module = self._module(made)
                if made in self.programs:
                    self.add([made], f"itself: {output}")
                elif os.path.basename(plain(module)) in LIBRARIES:
                    self._object(path, module, changed)
                elif module:
                    self._open(module)
                else:
                    left.append(made)

    def _module(self, output: str) -> str:
        """The shared library this is or links to, or nothing."""
        return next((o for o in self.graph.beside.get(output, [output])
                     if o.endswith(MODULES)), "")

    def _open(self, output: str) -> None:
        bits = self.record.opened.get(plain(output), 0)
        if output.endswith(MODULES):
            bits &= ~self.record.starting
            if (folder := self._folder(output)).startswith("plugins/"):
                self.add_in([folder], f"of the plugin {output}")
        self.add(self.record.names(bits), f"opens {output}")

    def _object(self, output: str, library: str, changed: set[str]) -> None:
        """What the engine or the editor is linked from."""
        source = next(iter(self.graph.made_of.get(output, [])), "")
        headers = [f for f in changed if f != source and self._matters(f)
                   and output in self.graph.uses.get(f, ())]
        if not headers:
            if source in changed:
                before, now = self.before(source), self.now(source)
                if before and now and is_same(before, now):
                    return  # the lines its log messages and checks name moved
            elif output in self.graph.uses.get(f"{self.build}/engine/{STAMP}", ()):
                return
        # A new test, or one that could not be measured.
        known = set(self.record.programs) - self.record.unmeasured
        self.add(self.real.keys() - known, "not in the record")
        if source not in self.record.sources:
            if source.startswith(SOURCES):
                # A new one says nothing by itself. Others are newer than the
                # record, or of a platform it is not of.
                if self.before(source) is not None:
                    self.add(self.record.users_near(source), f"is near {source}")
            # What Qt makes of a header is seen in the header's own source.
            elif "_autogen/" not in output:
                for linked in self.graph.beside.get(library, [library]):
                    self.add(self.graph.uses.get(linked, ()), output)
            return
        if headers or source not in changed:
            self.add(self.record.users(source),
                     f"uses {source}, changed by {min(headers, default='the build')}")
        if source in changed:
            self._source(source)

    def _matters(self, file: str) -> bool:
        before, now = self.before(file), self.now(file)
        if not before or not now:
            return False  # what includes it has changed itself
        return not only_declares_more(before, now)

    def _source(self, file: str) -> None:
        """One of the engine's or the editor's own .cpp."""
        record = self.record
        before, now = self.before(file), self.now(file)
        if before is None or now is None:
            self.add(record.users(file), f"uses {file}")
            return
        functions = self._in(before, file)
        old, new = without_comments(before), without_comments(now)
        places = declaration_places(old)
        registers = False
        for tag, a, b, c, d in difflib.SequenceMatcher(
                None, old, new, autojunk=False).get_opcodes():
            said = [line for line in old[a:b] + new[c:d] if line]
            if tag == "equal" or all(line.startswith("#include") for line in said):
                continue
            # The lines from 1; what is put in between two is in what both are.
            spans = [(n, n) for n in range(a + 1, b + 1) if old[n - 1]]
            for span in spans or [(a, a + 1)]:
                found = self._innermost(functions, *span)
                if not found and (spans or a not in places):
                    self.add(record.users(file), f"uses {file}")
                for first, _, loads, bits in found:
                    if loads:
                        registers = True
                        self.add(record.users(file), f"uses {file}")
                    else:
                        self.add(record.names(bits), f"runs {file}:{first}")
        if registers:
            self.add_in(WHOLE, f"looks at what {file} registers")

    @staticmethod
    def _innermost(functions, start: int, end: int):
        """The functions of the least span around some lines."""
        around = [f for f in functions if f[0] <= start and end <= f[1]]
        if not around:
            return []
        least = min(b - a for a, b, _, _ in around)
        return [f for f in around if f[1] - f[0] == least]

    def _in(self, text: str, file: str):
        """The recorded functions by the lines they have in this text."""
        source = self.record.sources[file]
        if source["text"] == text:
            return source["functions"]
        there = {}  # line -> line, for those that are the same
        for a, b, size in difflib.SequenceMatcher(
                None, source["text"].split("\n"), text.split("\n"),
                autojunk=False).get_matching_blocks():
            there.update((a + i + 1, b + i + 1) for i in range(size))
        return [(there[a], there[b], loads, bits)
                for a, b, loads, bits in source["functions"]
                if a in there and b in there]
