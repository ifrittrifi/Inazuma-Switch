#!/usr/bin/env bash
# Siapkan toolkit nx-mod (dipin) dengan patch dari basara-3-nx: tools/setup.sh <nx> [terjemah]
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd); NX=$1
: "${DEVKITPRO:=/opt/devkitpro}"; export DEVKITPRO
rm -rf "$NX/libdol-nx" "$NX/libwii-nx" "$NX/wii-nx" "$NX/aurora-wiicompiled"; mkdir -p "$NX"
ambil() {
    git init -q "$NX/$1"
    for i in 1 2 3 4 5; do git -C "$NX/$1" fetch -q --depth 1 "https://github.com/nx-mod/$1.git" "$2" && break; sleep 10; done
    git -C "$NX/$1" checkout -q "$2"; echo "$1 $2"
}
ambil libdol-nx 2f8b8cbd5cd0ec93225de8821594130125bf7f66
ambil libwii-nx 7b9e21769b4b4c85a9110fda9fc9d64fcde0071a
ambil wii-nx 3bf37cc66caa7e404cfda84b517988d04b48785c
ambil aurora-wiicompiled 971ecad0f26a6e2c3d9a89e0838ac959757fd868
for t in libdol-nx libwii-nx; do
    for p in "$repo/patches/$t"/*.patch; do git -C "$NX/$t" apply "$p"; echo "patch $(basename "$p")"; done
done
# ccache lewat WIINX_LAUNCHER (wiinx-build aslinya hanya mengenal distcc)
sed -i 's/^launcher=$/launcher=${WIINX_LAUNCHER:-}/' "$NX/libdol-nx/tools/wiinx-build"
grep -q 'WIINX_LAUNCHER' "$NX/libdol-nx/tools/wiinx-build"
# Renderer: lapisan Vulkan di renderer/, driver NVK dari MesaBO2-Switch, glslang untuk shader yang ditulis saat bermain
cp "$repo"/renderer/* "$NX/libdol-nx/src/platform/gpu/"
[ "${2:-}" = terjemah ] && exit 0
bash "$repo/tools/siapkan_vulkan.sh" "$NX"
