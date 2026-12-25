#!/usr/bin/env bash
# Build UAM (deko3d's GLSL shader compiler) as a static library for the
# Switch, so libdol-nx's deko3d renderer can compile shaders on the console.
#
#   tools/build-uam.sh [nx-root]
#
# Same recipe as nx-mod/haloce-nx tools/switch_build.py (_uam_build): UAM at a
# pinned commit, haloce-nx's uam.patch, a meson cross build with devkitA64,
# and the thin archive repacked into an ordinary one. The result lands where
# libdol-nx's cmake/game looks by default:
#
#   <nx-root>/haloce-nx/build/switch/third_party/uam   patched source
#   <nx-root>/haloce-nx/build/switch/uam/libuam.a      library (+ meson/)
#
# Needs: git, meson, ninja, bison >= 3, flex, python3-mako, devkitA64 + libnx.
set -euo pipefail

NX_ROOT=${1:-$HOME/nx}
: "${DEVKITPRO:=/opt/devkitpro}"

UAM_URL=https://github.com/devkitPro/uam.git
UAM_COMMIT=5a5afc2bae8b55409ab36ba45be63fcb73f68993
HALO_COMMIT=d3d31f5aac171bc43daf412260c78458aa45b490   # nx-mod/haloce-nx, branch switch
PATCH_URL=https://raw.githubusercontent.com/nx-mod/haloce-nx/$HALO_COMMIT/port/switch/uam.patch

SWITCH_DIR=$NX_ROOT/haloce-nx/build/switch
UAM_DIR=$SWITCH_DIR/third_party/uam
BUILD_DIR=$SWITCH_DIR/uam
PATCH=$NX_ROOT/haloce-nx/port/switch/uam.patch
BIN=$DEVKITPRO/devkitA64/bin

for tool in git meson ninja bison flex python3; do
    command -v $tool >/dev/null || { echo "missing: $tool" >&2; exit 1; }
done
python3 -c "import mako" 2>/dev/null || { echo "missing: python3-mako" >&2; exit 1; }
[ -x "$BIN/aarch64-none-elf-gcc" ] || { echo "devkitA64 not found at $BIN" >&2; exit 1; }

mkdir -p "$(dirname "$PATCH")" "$(dirname "$UAM_DIR")" "$BUILD_DIR"
cp "$(cd "$(dirname "$0")/.." && pwd)/patches/uam.patch" "$PATCH"   # salinan dari $PATCH_URL

marker="$UAM_COMMIT $(sha256sum "$PATCH" | cut -d' ' -f1)"
if [ ! -f "$UAM_DIR/.patched" ] || [ "$(cat "$UAM_DIR/.patched")" != "$marker" ]; then
    rm -rf "$UAM_DIR"
    git init -q "$UAM_DIR"
    for i in 1 2 3 4 5; do git -C "$UAM_DIR" fetch -q --depth 1 "$UAM_URL" "$UAM_COMMIT" && break; sleep 10; done
    git -C "$UAM_DIR" checkout -q FETCH_HEAD
    git -C "$UAM_DIR" apply "$PATCH"
    echo "$marker" > "$UAM_DIR/.patched"
    echo ">> UAM ${UAM_COMMIT:0:12} fetched and patched"
fi

arch="'-march=armv8-a', '-mtune=cortex-a57', '-mtp=soft', '-fPIE'"
cat > "$BUILD_DIR/cross.ini" <<EOF
[binaries]
c = '$BIN/aarch64-none-elf-gcc'
cpp = '$BIN/aarch64-none-elf-g++'
ar = '$BIN/aarch64-none-elf-gcc-ar'
strip = '$BIN/aarch64-none-elf-strip'

[built-in options]
c_args = [$arch, '-D__SWITCH__', '-isystem', '$DEVKITPRO/libnx/include']
cpp_args = [$arch, '-D__SWITCH__', '-isystem', '$DEVKITPRO/libnx/include']
c_link_args = ['-specs=$DEVKITPRO/libnx/switch.specs', $arch, '-L$DEVKITPRO/libnx/lib', '-lnx']
cpp_link_args = ['-specs=$DEVKITPRO/libnx/switch.specs', $arch, '-L$DEVKITPRO/libnx/lib', '-lnx']

[properties]
needs_exe_wrapper = true

[host_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'
EOF
printf "[binaries]\nbison = '%s'\n" "$(command -v bison)" > "$BUILD_DIR/native.ini"

# b_staticpic=false: -fPIC breaks thread-locals under devkitA64's -mtp=soft
# (see haloce-nx's comment); -fPIE uses local-exec, which works.
rm -rf "$BUILD_DIR/meson"
meson setup -Db_staticpic=false --cross-file "$BUILD_DIR/cross.ini" \
    --native-file "$BUILD_DIR/native.ini" "$BUILD_DIR/meson" "$UAM_DIR" >/dev/null
ninja -C "$BUILD_DIR/meson" libuam.a
rm -f "$BUILD_DIR/libuam.a"
(cd "$BUILD_DIR/meson" && "$BIN/aarch64-none-elf-ar" rcs "$BUILD_DIR/libuam.a" $("$BIN/aarch64-none-elf-ar" t libuam.a))
ls -la "$BUILD_DIR/libuam.a"
echo ">> UAM ready: $BUILD_DIR/libuam.a"
