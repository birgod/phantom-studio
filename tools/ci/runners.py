#!/usr/bin/env python3
"""The jobs of a run that GitHub found no hosted runner for.

    tools/ci/runners.py excuse <run-id> <attempt>   fail unless every job of the attempt
                                                    that failed is a macOS one that got no
                                                    runner (ci.yml's ci-ok)
    tools/ci/runners.py rerun <run-id> <attempt>    run the failed jobs again if one got no
                                                    runner (rerun.yml)

macOS arm64 runners run short: a job that waits about 15 minutes for one is
cancelled with "not acquired by Runner", whatever its timeout-minutes says
(that counts from when a runner takes it). Nothing in the change is wrong
then, so ci-ok lets a macOS job lost that way through, and rerun.yml tries it
again, a few times at most. A run a newer one has made moot is left alone: its
rerun would join the newer run's concurrency group and cancel it.

gh does the talking (GH_TOKEN, GH_REPO).
"""

import argparse
import json
import os
import subprocess
import sys
import time

LOST = "not acquired by Runner"
# Attempts in all, the first included.
MAX_ATTEMPTS = 4


def gh(*args: str, attempts: int = 1) -> str:
    """GitHub answers a request in some hundreds with a 5xx: what may be asked
    twice gets more attempts."""
    for attempt in range(1, attempts + 1):
        result = subprocess.run(["gh", *args], capture_output=True, text=True)
        if result.returncode == 0:
            break
        if attempt < attempts:
            time.sleep(5 * attempt)
    if result.returncode != 0:
        sys.stderr.write(result.stderr)
        result.check_returncode()
    return result.stdout


def api(path: str, *args: str):
    return json.loads(gh("api", f"repos/{os.environ['GH_REPO']}/{path}", *args, attempts=4))


def failed_jobs(run: int, attempt: int) -> list[dict]:
    # A nightly has some 180 jobs: asked for 100 at once, GitHub gives up (502).
    pages = api(f"actions/runs/{run}/attempts/{attempt}/jobs?per_page=30",
                "--paginate", "--slurp")
    return [
        job
        for page in pages
        for job in page["jobs"]
        if job["status"] == "completed"
        and job["conclusion"] in ("failure", "cancelled", "timed_out")
    ]


def lost(job: dict) -> bool:
    # A job's id is its check run's.
    notes = api(f"check-runs/{job['id']}/annotations")
    return any(LOST in note.get("message", "") for note in notes)


def on_macos(job: dict) -> bool:
    return any(label.startswith("macos") for label in job.get("labels") or [])


def newest_beside(info: dict) -> int:
    """The newest run of those in the run's concurrency group: a pull
    request's are its own, all others of a branch share one, however they were
    started (ci.yml)."""
    of_pull_request = info["event"] == "pull_request"
    runs = api(f"actions/workflows/{info['workflow_id']}/runs", "-X", "GET",
               "-f", f"branch={info['head_branch']}", "-f", "per_page=100")["workflow_runs"]
    return max((run["id"] for run in runs
                if (run["event"] == "pull_request") == of_pull_request),
               default=info["id"])


def excuse(run: int, attempt: int) -> int:
    failed = failed_jobs(run, attempt)
    if not failed:
        print("A job failed, but the run lists none that did")
        return 1
    blocking = []
    for job in failed:
        if on_macos(job) and lost(job):
            print(f"::warning::{job['name']} got no runner: not built here, rerun.yml tries again")
        else:
            print(f"{job['name']}: {job['conclusion']}")
            blocking.append(job)
    return 1 if blocking else 0


def rerun(run: int, attempt: int) -> int:
    lost_jobs = [job for job in failed_jobs(run, attempt) if lost(job)]
    if not lost_jobs:
        print("No job went without a runner")
        return 0
    for job in lost_jobs:
        print(f"{job['name']} got no runner")
    if attempt >= MAX_ATTEMPTS:
        print(f"Attempt {attempt} of {MAX_ATTEMPTS}: no more")
        return 0
    info = api(f"actions/runs/{run}")
    newest = newest_beside(info)
    if newest > run:
        print(f"Run {newest} is newer: leaving this one")
        return 0
    gh("run", "rerun", str(run), "--failed", "--repo", os.environ["GH_REPO"])
    print(f"Running the failed jobs again (attempt {attempt + 1})")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("command", choices=("excuse", "rerun"))
    parser.add_argument("run", type=int)
    parser.add_argument("attempt", type=int)
    args = parser.parse_args()
    return {"excuse": excuse, "rerun": rerun}[args.command](args.run, args.attempt)


if __name__ == "__main__":
    sys.exit(main())
