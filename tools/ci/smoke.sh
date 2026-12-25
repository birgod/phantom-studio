#!/usr/bin/env bash
# Starts what a package holds, on a machine that never built it: the runtime
# on an empty project, the export it writes, and the editor until its window
# is up. What it catches is what a build tree hides: a library, a Qt plugin or
# a QML module the package does not carry.
#
#   tools/ci/smoke.sh <folder with the packages> <platform>
#
# On Linux the .deb is installed (sudo), so its dependencies are tried too.
set -euo pipefail

DIST="$(cd "$1" && pwd)"
PLATFORM="$2"
WORK="${RUNNER_TEMP:-${TMPDIR:-/tmp}}/ph-smoke"
rm -rf "$WORK"
mkdir -p "$WORK/project/assets"
printf '[phantom]\nname = "Smoke"\n\n[paths]\nassets = "assets"\n' \
    > "$WORK/project/phantom.toml"

export PH_USER_DIR="$WORK/user"
export SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy

EXE=""
case "$PLATFORM" in
linux-*)
    sudo apt-get update -q
    sudo apt-get install -y -q --no-install-recommends "$DIST"/*.deb
    APP=/usr/lib/phantomstudio
    EDITOR=/usr/bin/PhantomStudio
    # No display; Windows and macOS runners have a desktop.
    export QT_QPA_PLATFORM=offscreen
    ;;
windows-*)
    # Git Bash has no unzip; Windows' own tar (bsdtar) reads zip.
    mkdir -p "$WORK/app"
    "$(cygpath -S -u)/tar.exe" -xf "$DIST"/PhantomStudio-*.zip -C "$WORK/app"
    APP="$(find "$WORK/app" -name PhantomStudio.exe -printf '%h\n' | head -n 1)"
    EDITOR="$APP/PhantomStudio.exe"
    EXE=.exe
    ;;
macos-*)
    hdiutil attach -nobrowse -readonly -mountpoint "$WORK/image" "$DIST"/*.dmg
    cp -R "$WORK/image/Phantom Studio.app" "$WORK/"
    hdiutil detach "$WORK/image"
    APP="$WORK/Phantom Studio.app/Contents/MacOS"
    EDITOR="$APP/PhantomStudio"
    ;;
*)
    echo "Unknown platform $PLATFORM" >&2
    exit 64
    ;;
esac

expect() {
    local want="$1"
    shift
    local got=0
    "$@" || got=$?
    if [ "$got" -ne "$want" ]; then
        echo "::error::$* exited with $got, not $want"
        exit 1
    fi
}

# 2: it started, and the project runs nothing.
expect 2 "$APP/PhantomRuntime$EXE" "$WORK/project" --headless --gpu off
# Exported in both forms, each of which runs without what it was made with.
expect 0 "$APP/PhantomRuntime$EXE" "$WORK/project" --headless --gpu off \
    --export "$WORK/export" --as folder
expect 2 "$WORK/export/PhantomRuntime$EXE" --headless --gpu off
expect 0 "$APP/PhantomRuntime$EXE" "$WORK/project" --headless --gpu off \
    --export "$WORK/application" --as application
SMOKE="$WORK/application/Smoke$EXE"
if [[ "$PLATFORM" == macos-* ]]; then
    SMOKE="$WORK/application/Smoke.app/Contents/MacOS/Smoke"
    codesign --verify --deep --strict "$WORK/application/Smoke.app"
fi
expect 2 "$SMOKE" --headless --gpu off

# A plugin as a person adds one, none being in the package: its .phplugin
# installed (running at once), then found again at the next start, and in the
# editor below.
PLUGIN="$(ls "$DIST"/SQLite-*-"$PLATFORM".phplugin)"
expect 0 "$APP/PhantomRuntime$EXE" --headless --gpu off --install-plugin "$PLUGIN"
code=0
"$APP/PhantomRuntime$EXE" "$WORK/project" --headless --gpu off \
    > "$WORK/runtime.out" 2>&1 || code=$?
if [ "$code" -ne 2 ] || ! grep -q "loaded SQLite" "$WORK/runtime.out"; then
    cat "$WORK/runtime.out"
    echo "::error::the installed plugin did not load at the next start ($code)"
    exit 1
fi

# The editor has no way to be told to quit: it passes when it is still up
# after this long, and nothing it logged says it went without a part.
"$EDITOR" > "$WORK/editor.out" 2>&1 &
EDITOR_PID=$!
sleep 45
if ! kill -0 "$EDITOR_PID" 2>/dev/null; then
    code=0
    wait "$EDITOR_PID" || code=$?
    cat "$WORK/editor.out"
    echo "::error::the editor quit with $code"
    exit 1
fi
# SIGTERM is how a session or a service manager ends it: it must quit, and
# not leave wait below hanging until the job's timeout.
kill "$EDITOR_PID"
for _ in $(seq 30); do
    kill -0 "$EDITOR_PID" 2>/dev/null || break
    sleep 1
done
if kill -0 "$EDITOR_PID" 2>/dev/null; then
    kill -KILL "$EDITOR_PID"
    cat "$WORK/editor.out"
    echo "::error::the editor was still up 30 s after SIGTERM"
    exit 1
fi
wait "$EDITOR_PID" || true
if grep -rsEi 'is not installed|is not a type|cannot load library|qt platform plugin' \
    "$WORK/editor.out" "$PH_USER_DIR/logs"; then
    echo "::error::the editor went without a part (above)"
    exit 1
fi
echo "Smoke test passed on $PLATFORM"
