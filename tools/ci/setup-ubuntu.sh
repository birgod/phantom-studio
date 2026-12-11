#!/usr/bin/env bash
# Prepares Ubuntu 24.04 (a GitHub runner, or the same image under docker) to
# build and test: the compiler, the pinned Python tools, dxc, and what the
# build and the tests find on the system rather than through Conan.
#
#   tools/ci/setup-ubuntu.sh [tools dir]     default: ~/.local/ph-ci
#
# Puts the tools first on PATH through $GITHUB_PATH when there is one; under
# docker, source <tools dir>/env.sh instead.
set -euo pipefail

TOOLS_DIR="${1:-$HOME/.local/ph-ci}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SUDO=""
if [ "$(id -u)" -ne 0 ]; then SUDO=sudo; fi

# GCC 14 is the newest Ubuntu 24.04 ships, and what a release links against
# sets the oldest system it runs on (glibc 2.39).
PACKAGES=(
    gcc-14 g++-14 make pkg-config ccache mold git curl ca-certificates file
    # Where a test that crashed was (tools/ci/backtraces.sh).
    gdb
    python3 python3-venv
    autoconf automake libtool bison flex perl xz-utils zstd unzip patchelf
    # Qt's .7z archives (7-Zip drops links that go through links).
    libarchive-tools
    # Conan's xorg/system checks for exactly these.
    libx11-dev libx11-xcb-dev libfontenc-dev libice-dev libsm-dev libxau-dev
    libxaw7-dev libxcomposite-dev libxcursor-dev libxdamage-dev libxdmcp-dev
    libxext-dev libxfixes-dev libxi-dev libxinerama-dev libxkbfile-dev
    libxmu-dev libxmuu-dev libxpm-dev libxrandr-dev libxrender-dev libxres-dev
    libxss-dev libxt-dev libxtst-dev libxv-dev libxxf86vm-dev libxcb-glx0-dev
    libxcb-render0-dev libxcb-render-util0-dev libxcb-xkb-dev
    libxcb-icccm4-dev libxcb-image0-dev libxcb-keysyms1-dev libxcb-randr0-dev
    libxcb-shape0-dev libxcb-sync-dev libxcb-xfixes0-dev libxcb-xinerama0-dev
    libxcb-dri3-dev uuid-dev libxcb-cursor-dev libxcb-dri2-0-dev
    libxcb-present-dev libxcb-composite0-dev libxcb-ewmh-dev libxcb-res0-dev
    libxcb-util-dev
    # What SDL and Qt's prebuilt kit open from the system.
    libxkbcommon-dev libxkbcommon-x11-0 libxcb-cursor0 libwayland-dev libdecor-0-dev
    wayland-protocols
    libegl-dev libgl-dev libgles-dev libdbus-1-dev libudev-dev
    # GLVND's libOpenGL, which Open3D's build looks for (its viewer, which
    # PhantomOpen3D leaves unlinked).
    libopengl-dev
    libasound2-dev libpulse-dev libfontconfig-dev libglib2.0-0t64
    # LogicalAccess's PC/SC readers talk to the system's pcscd through it.
    libpcsclite-dev
    # libavbridge decodes and encodes through GStreamer on Linux; the plugins
    # are what the media tests play their movies with.
    libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev
    gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-libav
    # Vulkan with no GPU (lavapipe): the render tests run instead of skipping.
    mesa-vulkan-drivers libvulkan1
    # Some tests read a TrueType font or make a movie with ffmpeg.
    fonts-dejavu-core ffmpeg
)
$SUDO apt-get update -q
$SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y -q \
    --no-install-recommends "${PACKAGES[@]}"
$SUDO update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-14 140 \
    --slave /usr/bin/g++ g++ /usr/bin/g++-14
$SUDO update-alternatives --install /usr/bin/cc cc /usr/bin/gcc-14 140
$SUDO update-alternatives --install /usr/bin/c++ c++ /usr/bin/g++-14 140

mkdir -p "$TOOLS_DIR/bin"
python3 -m venv "$TOOLS_DIR/venv"
"$TOOLS_DIR/venv/bin/pip" install -q -r "$HERE/requirements.txt"
for TOOL in conan cmake ctest cpack clang-format; do
    ln -sf "$TOOLS_DIR/venv/bin/$TOOL" "$TOOLS_DIR/bin/$TOOL"
done

# dxc from Microsoft's release: the engine compiles its shaders with whatever
# dxc is on PATH, and building the vendored one takes longer than the engine.
DXC_URL=https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/linux_dxc_2026_11_25.x86_x64.tar.gz
DXC_SHA256=71ee050836a94a9086dd8dfae37c7aa82e7bec55743f4601c3c38d6fb648f005
if [ "$(uname -m)" = x86_64 ] && [ ! -x "$TOOLS_DIR/dxc/bin/dxc" ]; then
    curl -fsSL -o "$TOOLS_DIR/dxc.tar.gz" "$DXC_URL"
    echo "$DXC_SHA256  $TOOLS_DIR/dxc.tar.gz" | sha256sum -c -
    mkdir -p "$TOOLS_DIR/dxc"
    tar -xzf "$TOOLS_DIR/dxc.tar.gz" -C "$TOOLS_DIR/dxc"
    rm "$TOOLS_DIR/dxc.tar.gz"
fi

# The build runs `conan install` with no profile, so CI's is the default.
CONAN_HOME="$("$TOOLS_DIR/bin/conan" config home)"
mkdir -p "$CONAN_HOME/profiles"
cp "$HERE/conan/linux" "$CONAN_HOME/profiles/default"

cat > "$TOOLS_DIR/env.sh" <<EOF
export PATH="$TOOLS_DIR/bin:$TOOLS_DIR/dxc/bin:\$PATH"
EOF
if [ -n "${GITHUB_PATH:-}" ]; then
    echo "$TOOLS_DIR/bin" >> "$GITHUB_PATH"
    echo "$TOOLS_DIR/dxc/bin" >> "$GITHUB_PATH"
fi
