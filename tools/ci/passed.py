#!/usr/bin/env python3
"""The commit a push to main is compared with: the newest one CI passed on.

    tools/ci/passed.py <branch>

Not the push before: a newer push cancels the older run, and what only that
run would have built went untested. Compared with the last one that passed, a
change stays in the plan (tools/ci/plan.py) until a run with it has passed.

Only runs of a push count. One started by hand builds the plugins it was
asked for, not the ones that changed.

Prints nothing when no run passed on a commit HEAD comes from. Fails when
GitHub does not answer: a run that passed on a guess would hide what it left
out from every later one.

gh does the talking (GH_TOKEN, GH_REPO).
"""

import subprocess
import sys
import time

import runners

ATTEMPTS = 3


def passed_runs(branch: str) -> list[dict]:
    """Newest first."""
    for attempt in range(1, ATTEMPTS + 1):
        try:
            return runners.api(
                "actions/workflows/ci.yml/runs", "-X", "GET", "-f", f"branch={branch}",
                "-f", "event=push", "-f", "status=success", "-f", "per_page=100",
            )["workflow_runs"]
        except (subprocess.CalledProcessError, ValueError):
            if attempt == ATTEMPTS:
                raise
            time.sleep(10 * attempt)
    return []


def in_history(commit: str) -> bool:
    """False for one a force push has taken out as well."""
    return subprocess.run(["git", "merge-base", "--is-ancestor", commit, "HEAD"],
                          capture_output=True).returncode == 0


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    for run in passed_runs(sys.argv[1]):
        if in_history(run["head_sha"]):
            print(f"Last passed: {run['head_sha']} (run {run['id']})", file=sys.stderr)
            print(run["head_sha"])
            return 0
    print("No run passed on a commit HEAD comes from", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
