#!/usr/bin/env bash
# Runs what ci.yml's Linux x64 job runs, in ubuntu:24.04 held to a runner's 4
# CPUs, to reproduce a CI failure on this machine.
#
#   tools/ci/docker-linux.sh <work dir>
#
# The work dir keeps the build tree, ccache and Conan's packages between runs
# (a second run starts where the first stopped). The container runs as root, so
# what it writes there is root's.
set -euo pipefail

WORK="$(realpath "$1")"
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mkdir -p "$WORK/src" "$WORK/run" "$WORK/home"

# The checkout CI makes: tracked files and the two submodules, not
# SDL_shadercross (dxc comes prebuilt).
(cd "$SRC" && {
    git ls-files --recurse-submodules | grep -v '^3rdparty/SDL_shadercross/'
    git ls-files --others --exclude-standard
} | rsync -a --files-from=- . "$WORK/src/")

docker run --rm --cpus 4 --memory 12g \
    -v "$WORK/src:/src" -v "$WORK/run:/work" -v "$WORK/home:/root" \
    -w /src ubuntu:24.04 bash -c '
set -euo pipefail
tools/ci/setup-ubuntu.sh /opt/ph-ci > /work/setup.log 2>&1
source /opt/ph-ci/env.sh
export CCACHE_DIR=/work/ccache CCACHE_MAXSIZE=1500M QT_QPA_PLATFORM=offscreen
export PH_CI_PLUGINS="$(python3 tools/ci/plan.py --list linux-x64)"
step() { local name=$1; shift; local t0=$(date +%s); "$@" > /work/$name.log 2>&1
         local status=$?; echo "$name $(( $(date +%s) - t0 )) s (exit $status)" | tee -a /work/times.txt
         return $status; }
set +e
step configure cmake -S /src -B /work/build -G "Unix Makefiles" -C tools/ci/pr.cmake || exit 1
step build cmake --build /work/build -j 4 || exit 1
step test ctest --test-dir /work/build -j 4 --timeout 900 --output-on-failure --repeat until-pass:2
'
