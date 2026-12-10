#!/usr/bin/env bash
# Runs each test that failed in the last ctest run again under the debugger and
# prints where every thread was when it stopped: a crash on a runner nobody can
# sit at is otherwise only "SEGFAULT".
#
#   tools/ci/backtraces.sh <build dir>
set -uo pipefail

BUILD="$1"
FAILED="$BUILD/Testing/Temporary/LastTestsFailed.log"
[ -f "$FAILED" ] || exit 0

# macOS has no timeout; Homebrew's coreutils call it gtimeout.
limit=""
for tool in timeout gtimeout; do
    if command -v "$tool" >/dev/null; then
        limit="$tool 300"
        break
    fi
done

# A handful is enough to read; a broken build fails hundreds.
count=0
while IFS=: read -r _ name; do
    count=$((count + 1))
    [ "$count" -le 5 ] || break
    # The test's command line, as ctest runs it. A read loop, not mapfile:
    # macOS has bash 3.2.
    argv=()
    while IFS= read -r arg; do argv+=("$arg"); done < <(
        ctest --test-dir "$BUILD" -N -V -R "^${name//./\\.}\$" |
            sed -n 's/^.*Test command: //p' | head -1 | xargs -n1 printf '%s\n')
    [ "${#argv[@]}" -gt 0 ] || continue
    echo "::group::$name"
    if command -v gdb >/dev/null; then
        # The crashed thread's registers and code first: without debug
        # information they are what says which pointer was bad (with it,
        # bt full says so by name, arguments whole).
        $limit gdb -batch -q -ex "set print frame-arguments all" -ex run \
            -ex "info registers" -ex 'x/12i $pc-24' \
            -ex "bt full 8" -ex "frame 1" -ex 'x/24i $pc-64' \
            -ex "thread apply all bt 30" --args "${argv[@]}"
    elif command -v lldb >/dev/null; then
        $limit lldb -b -o run -o "bt all" -- "${argv[@]}"
    fi
    echo "::endgroup::"
done < "$FAILED"
exit 0
