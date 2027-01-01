"""Records what each test program runs of the engine and the editor, and which
files it opens.

The programs are those of the ordinary build tree. Only the two libraries are
others: built in a tree of their own with GCC's coverage, and put before theirs
by LD_LIBRARY_PATH. Linux alone, with GCC and strace.
"""

import functools
import gzip
import json
import operator
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from . import gcov, tests

TIMEOUT = 1800  # seconds
LIBRARIES = {"PhEngine": "engine", "PhEditor": "editor"}
# -O1, or the image processing of some tests takes minutes. Early inlining
# comes before the counters: what it takes in would seem never to run.
FLAGS = ("--coverage -fno-early-inlining -fprofile-update=prefer-atomic "
         "'-fprofile-filter-files=.*/(engine|editor)/src/.*[.]cpp'")
# The descriptor's path (-y), as programs open relative to a folder too.
OPENED = re.compile(r"\) = \d+<(/[^>]*)>")
EXECUTED = re.compile(r'execve\("(/[^"]*)"')


def build_libraries(root: Path, tree: Path, jobs: int) -> None:
    subprocess.run(["cmake", "-S", root, "-B", tree, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DPH_ENABLE_TESTING=OFF",
                    f"-DCMAKE_CXX_FLAGS={FLAGS}",
                    "-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG"],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["cmake", "--build", tree, "-j", str(jobs),
                    "--target", *LIBRARIES], check=True)


def _opened(trace: Path, root: Path, build: Path, tree: Path) -> set[str]:
    found = set()
    with open(trace, encoding="utf-8", errors="replace") as lines:
        for line in lines:
            match = OPENED.search(line) or EXECUTED.search(line)
            if not match or not match[1].startswith(f"{root}/"):
                continue
            path = Path(match[1])
            if path.is_relative_to(tree) or (path.is_relative_to(build) and
                                             not path.is_relative_to(build / "bin")):
                continue
            found.add(str(path.relative_to(root)))
    return found


# Whether it can be told what ran, the functions by .gcda, and the files.
Ran = tuple[bool, dict[str, set[int]], set[str]]


def _end(group: int) -> None:
    """strace, which -D keeps from being the parent, writes the rest and leaves
    once the last process has: what a test leaves behind, such as the build
    servers of dotnet, would stay for a quarter of an hour."""
    for ask in (0, signal.SIGTERM, signal.SIGKILL):
        try:
            if ask:
                os.killpg(group, ask)
            for _ in range(100):
                os.killpg(group, 0)
                time.sleep(0.02)
        except ProcessLookupError:
            return


def run(program: tests.Program, command: list[str], root: Path, build: Path,
        tree: Path, scratch: Path) -> Ran:
    shutil.rmtree(scratch, ignore_errors=True)
    scratch.mkdir(parents=True)
    environment = {**os.environ, **program.environment}
    environment["LD_LIBRARY_PATH"] = ":".join(
        filter(None, [str(tree / "bin"), environment.get("LD_LIBRARY_PATH")]))
    environment["GCOV_PREFIX"] = str(scratch / "gcda")
    environment.setdefault("QT_QPA_PLATFORM", "offscreen")
    trace = scratch / "trace"
    process = subprocess.Popen(
        ["strace", "-D", "-f", "--seccomp-bpf", "-qq", "-y", "-s", "4096",
         "-e", "trace=open,openat,execve", "-e", "status=successful",
         "-e", "signal=none", "-o", trace, *command],
        cwd=program.directory, env=environment, stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    try:
        # 1 is a failed test, which ran its code all the same.
        whole = process.wait(TIMEOUT) in (0, 1)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        whole = False
    _end(process.pid)
    files = _opened(trace, root, build, tree)
    counted = scratch / "gcda" / str(tree)[1:]
    ran = {str(f.relative_to(counted)): ids
           for f in counted.rglob("*.gcda") if (ids := gcov.ran(f))}
    # Nothing ran of a library that was loaded: it did not get to say.
    told = bool(ran) or f"{tree}/bin/lib" not in trace.read_text(errors="replace")
    shutil.rmtree(scratch)
    return whole and told, ran, files


def run_cases(program: tests.Program, *where: Path) -> Ran:
    """Each in a process of its own, as ctest has them."""
    whole, ran, files = True, defaultdict(set), set()
    for command in program.cases:
        told, case_ran, case_files = run(program, command, *where)
        whole &= told
        for path, ids in case_ran.items():
            ran[path] |= ids
        files |= case_files
    return whole, ran, files


def _sources(root: Path, tree: Path) -> dict[str, dict]:
    """The text of each and its functions by their lines, as .gcda and ident: one
    span has several, a template's or a constructor's."""
    found = {}
    for target, directory in LIBRARIES.items():
        for gcno in (tree / directory / "CMakeFiles" / f"{target}.dir").rglob("*.gcno"):
            counted = str(gcno.relative_to(tree).with_suffix(".gcda"))
            for function in gcov.functions(gcno):
                path = os.path.relpath(function.source, root)
                source = found.setdefault(path, {"functions": defaultdict(list)})
                source["functions"][function.start, function.end].append(
                    (counted, function.ident))
    for path, source in found.items():
        source["text"] = (root / path).read_text(encoding="utf-8")
    return found


def record(root: Path, build: Path, tree: Path, output: Path, jobs: int) -> None:
    # Now: it takes half an hour, in which they may be edited.
    sources = _sources(root, tree)
    programs = tests.read(root, build)
    names = sorted(programs)
    scratch = tree / "record"
    # What runs as the libraries are loaded, whatever a program then does.
    loaded: dict[str, set[int]] = defaultdict(set)
    for name in ("build/bin/PhReflectionCoverageTest", "build/bin/PhFontSearchTest"):
        program = programs[name.replace("build", str(build.relative_to(root)), 1)]
        listing = [program.command[0], "--gtest_list_tests"]
        for path, ids in run(program, listing, root, build, tree,
                             scratch / "loaded")[1].items():
            loaded[path] |= ids

    users: dict[tuple[str, int], int] = defaultdict(int)
    opened: dict[str, int] = defaultdict(int)
    unmeasured = []
    done, start = 0, time.monotonic()

    def take(index: int, result) -> None:
        nonlocal done
        whole, ran, files = result
        if not whole:
            unmeasured.append(names[index])
        for path, ids in ran.items():
            for ident in ids:
                users[path, ident] |= 1 << index
        for path in files:
            opened[path] |= 1 << index
        done += 1
        if sys.stdout.isatty() or done % 50 == 0 or done > len(together):
            print(f"{done}/{len(names)} programs, "
                  f"{time.monotonic() - start:.0f} s", flush=True)

    def measure(index: int):
        program = programs[names[index]]
        where = root, build, tree, scratch / str(index)
        found = run(program, program.command, *where)
        return index, found if found[0] else run_cases(program, *where)

    together = [i for i, n in enumerate(names) if not programs[n].serial]
    with ThreadPoolExecutor(jobs) as pool:
        for future in as_completed(pool.submit(measure, i) for i in together):
            take(*future.result())
    for i, name in enumerate(names):
        if programs[name].serial:
            take(*measure(i))

    for source in sources.values():
        source["functions"] = [
            [*lines, any(ident in loaded.get(counted, ()) for counted, ident in of),
             f"{functools.reduce(operator.or_, (users.get(f, 0) for f in of)):x}"]
            for lines, of in sorted(source["functions"].items())]
    result = {"programs": names, "unmeasured": sorted(unmeasured),
              "opened": {p: f"{bits:x}" for p, bits in sorted(opened.items())},
              "sources": sources}
    output.parent.mkdir(parents=True, exist_ok=True)
    with gzip.open(output, "wt", encoding="utf-8", compresslevel=6) as file:
        json.dump(result, file, ensure_ascii=False, separators=(",", ":"))
    print(f"{len(names)} programs, {len(sources)} sources; not measured: "
          f"{', '.join(sorted(unmeasured)) or 'none'}")
