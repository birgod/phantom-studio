#!/usr/bin/env python3
"""Builds, and runs the tests that what changed can affect.

    tools/test.py                  since the tests last passed here
    tools/test.py --all            every one
    tools/test.py -n               only says which, and why
    tools/test.py passed           takes it that they pass as it is now, as
                                   when CI has passed on it
    tools/test.py record           measures anew which test runs what

What fails beside the others runs again alone: a test that keeps time misses it
on a machine the rest of them is using. What fails then too is run again the
next time, whatever changes. The record says what of the engine each test
program runs (tools/affected/record.py); one that is some weeks old only finds a
few tests more or less than it had to. Without one all of them run. How a change
is judged, and what that can miss: tools/affected/select.py. Run them all before
a release.

CI runs it too (.github/workflows/build.yml).
"""

import argparse
import json
import os
import re
import subprocess
import sys
import traceback
import xml.etree.ElementTree as xml
from collections import defaultdict
from pathlib import Path

from affected import ninja, tests
from affected.select import Record, Selection
from affected.state import State, now

ROOT = Path(__file__).resolve().parent.parent
# What CI's machines are set up by, and what it builds with.
MACHINE = (".github/workflows/build.yml", "tools/ci/setup-", "tools/ci/pr.cmake")


def ctest(build: Path, names: list[str], times: dict[str, float], *options) -> set[str] | None:
    """The tests that did not pass; None if ctest did not get to the end."""
    folder = build / ".tests"
    listed, report = folder / "chosen.txt", folder / "report.xml"
    listed.write_text("\n".join(names) + "\n", encoding="utf-8")
    report.unlink(missing_ok=True)
    subprocess.run(["ctest", "--test-dir", build, "--timeout", "900",
                    "--output-on-failure", "--tests-from-file", listed,
                    "--output-junit", report, *options])
    if not report.exists():
        return None
    failed = set()
    for case in xml.parse(report).getroot().iter("testcase"):
        times[case.get("name")] = float(case.get("time") or 0)
        # One whose program is missing is said to be skipped, as those are that
        # skip themselves.
        skipped = case.find("skipped")
        if case.get("status") == "fail" or skipped is not None and not \
                skipped.get("message", "").startswith(("SKIP_", "Disabled")):
            failed.add(case.get("name"))
    return failed


def run(build: Path, names: list[str], jobs: int, times: dict[str, float]) -> set[str] | None:
    sys.stdout.flush()
    shown = ["--progress"] if sys.stdout.isatty() else []
    failed = ctest(build, names, times, "-j", str(jobs), *shown)
    if not failed:
        return failed
    print(f"\n{len(failed)} failed beside the others: again, alone", flush=True)
    return ctest(build, sorted(failed), {}, "-j", "1", "--repeat", "until-pass:2")


def choose(state: State, graph: ninja.Graph, outputs: dict[str, str],
           programs: dict[str, tests.Program], record: Path) -> dict[str, str]:
    """The programs to run, and why."""
    chosen = Selection(graph, Record.load(record), programs, state.before,
                       lambda path: now(ROOT, path))
    chosen.check()
    chosen.add(state.owed, "failed the last time")
    changed = state.changed()
    if os.environ.get("CI") and (by := [f for f in changed if f.startswith(MACHINE)]):
        chosen.add(programs, f"runs on a machine {by[0]} sets up")
    return chosen.select(changed, sorted(path for path, made in outputs.items()
                                         if state.outputs.get(path) != made))


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("what", nargs="?", choices=["run", "passed", "record"], default="run")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("-n", "--dry-run", action="store_true")
    parser.add_argument("-j", "--jobs", type=int, default=min(12, os.cpu_count() or 1))
    parser.add_argument("--build", type=Path, default=ROOT / "build", metavar="DIR")
    parser.add_argument("--no-build", action="store_true", help="it is up to date")
    parser.add_argument("--except", dest="left_out", type=Path, metavar="FILE",
                        help="leaves out the tests its lines match")
    args = parser.parse_args()
    build = args.build.resolve()
    folder = build / ".tests"
    record_file, state_file = folder / "record.json.gz", folder / "state.json"
    folder.mkdir(parents=True, exist_ok=True)

    if not args.no_build:
        if subprocess.run(["cmake", "--build", build, "-j", str(args.jobs)]).returncode:
            return 1
    if args.what == "record":
        from affected import record
        tree = ROOT / "build-coverage"
        if not args.no_build:
            record.build_libraries(ROOT, tree, args.jobs)
        record.record(ROOT, build, tree, record_file, max(1, args.jobs // 2))
        return 0

    programs = tests.read(ROOT, build)
    # Before the tests run: what is edited meanwhile has not passed.
    reached = State.of_now(ROOT)
    try:
        graph = ninja.Graph(ROOT, build)
        reached.outputs = graph.hashes()
    except Exception:  # as below
        traceback.print_exc(file=sys.stdout)
        graph = None
    if args.what == "passed":
        reached.save(state_file)
        return 0
    state = State.load(ROOT, state_file)
    why = dict.fromkeys(programs, "all")
    if not args.all:
        if not graph:
            print("The build tree cannot be read: all.")
        elif not state:
            print("They are not known to have passed here: all.")
        elif not record_file.exists():
            print("No record of what the tests run (tools/test.py record): all.")
        else:
            try:
                why = choose(state, graph, reached.outputs, programs, record_file)
            except Exception:  # whatever it is, no test may go missing by it
                traceback.print_exc(file=sys.stdout)
                print("It cannot be told which are affected: all.")

    times_file = folder / "times.json"
    times = json.loads(times_file.read_text()) if times_file.exists() else {}
    left_out = [re.compile(line) for line in args.left_out.read_text("utf-8").splitlines()
                if line and line[0] != "#"] if args.left_out else []
    for program in programs.values():
        program.tests = [t for t in program.tests
                         if not any(match.search(t) for match in left_out)]
    names = [t for p in sorted(why) for t in programs[p].tests]
    total = [t for p in programs.values() for t in p.tests]
    print(f"{len(why)} of {len(programs)} programs, {len(names)} of {len(total)} tests")
    if spent := sum(times.values()):
        print(f"{sum(times.get(t, 0) for t in names) / spent:.0%} of the time of all")
    reasons = defaultdict(list)
    for program, reason in why.items():
        reasons[reason].append(os.path.basename(program))
    for reason, of in sorted(reasons.items(), key=lambda r: -len(r[1])):
        shown = ", ".join(sorted(of)[:4]) + (" ..." if len(of) > 4 else "")
        print(f"  {len(of):4} {reason}: {shown}")
    if args.dry_run:
        return 0

    failed = run(build, names, args.jobs, times) if names else set()
    if failed is None:
        return 1
    times_file.write_text(json.dumps(times))
    reached.owed = sorted(p for p, of in programs.items() if failed & set(of.tests))
    if graph:
        reached.save(state_file)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
