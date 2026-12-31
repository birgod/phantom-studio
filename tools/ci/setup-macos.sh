#!/usr/bin/env bash
# Prepares a macOS arm64 runner to build and test: the pinned Python tools,
# ccache, and the Conan profile. The compiler is the image's Xcode.
#
#   tools/ci/setup-macos.sh [tools dir]     default: ~/.local/ph-ci
#
# Puts the tools first on PATH through $GITHUB_PATH when there is one.
set -euo pipefail

TOOLS_DIR="${1:-$HOME/.local/ph-ci}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

brew install --quiet ccache

mkdir -p "$TOOLS_DIR/bin"
python3 -m venv "$TOOLS_DIR/venv"
"$TOOLS_DIR/venv/bin/pip" install -q -r "$HERE/requirements.txt"
for TOOL in conan cmake ctest cpack ninja clang-format; do
    ln -sf "$TOOLS_DIR/venv/bin/$TOOL" "$TOOLS_DIR/bin/$TOOL"
done

# The build runs `conan install` with no profile, so CI's is the default.
CONAN_HOME="$("$TOOLS_DIR/bin/conan" config home)"
mkdir -p "$CONAN_HOME/profiles"
cp "$HERE/conan/macos" "$CONAN_HOME/profiles/default"

if [ -n "${GITHUB_PATH:-}" ]; then
    echo "$TOOLS_DIR/bin" >> "$GITHUB_PATH"
fi

# The image's .NET is in ~/.dotnet, where nethost does not look for hostfxr:
# the DotNet plugin builds, then finds no runtime to start.
if [ -n "${GITHUB_ENV:-}" ] && [ -z "${DOTNET_ROOT:-}" ] && [ -x "$HOME/.dotnet/dotnet" ]; then
    echo "DOTNET_ROOT=$HOME/.dotnet" >> "$GITHUB_ENV"
fi

# No servers left behind by one build for the next. On a runner dotnet ended
# with 1 at once and printed nothing, test after test; they are the likely
# cause, not a proven one.
if [ -n "${GITHUB_ENV:-}" ]; then
    {
        echo "DOTNET_CLI_USE_MSBUILD_SERVER=0"
        echo "MSBUILDDISABLENODEREUSE=1"
        echo "UseSharedCompilation=false"
    } >> "$GITHUB_ENV"
fi

# The image has Go in its tool cache only. Without it on PATH the Go plugin is
# left out of the build, and nothing fails.
if [ -n "${GITHUB_PATH:-}" ] && [ -n "${RUNNER_TOOL_CACHE:-}" ] && ! command -v go >/dev/null; then
    ls -d "$RUNNER_TOOL_CACHE"/go/*/arm64/bin | sort -V | tail -1 >> "$GITHUB_PATH"
fi
