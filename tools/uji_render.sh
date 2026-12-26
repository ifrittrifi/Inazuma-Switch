#!/usr/bin/env bash
# Bangun program uji renderer (tanpa game) untuk konsol: tools/uji_render.sh <nx> <hasil>
# Memastikan lapisan Vulkan terkompilasi dan tertaut dengan MesaBO2; dijalankan di simulasi oleh uji-render.yml.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd); NX=$1; OUT=$2; mkdir -p "$OUT/o"
: "${DEVKITPRO:=/opt/devkitpro}"; export DEVKITPRO; source "$NX/vulkan.env"
D=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-; L=$NX/libdol-nx; P=$DEVKITPRO/portlibs/switch
A="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -D__SWITCH__ -ffunction-sections"
I="-I$L/src/platform/gpu -I$L/src/cpu/include -I$L/include -I$VULKAN_HEADERS -I$GLSLANG_DIR/include -I$GLSLANG_DIR/include/glslang -I$NX/xxhash -isystem $DEVKITPRO/libnx/include"
[ -f "$NX/xxhash/xxhash.h" ] || { mkdir -p "$NX/xxhash"; curl -fsSL --retry 6 --retry-all-errors --retry-delay 5 -o "$NX/xxhash/xxhash.h" https://raw.githubusercontent.com/Cyan4973/xxHash/v0.8.3/xxhash.h; }
for f in "$repo/sim/uji_render.cpp" "$L"/src/format/gx/*.cpp "$L"/src/platform/gpu/{dk_device,dk_frame,dk_resources,dk_shader,dk_gx_state,dk_gx_renderer,dkvk,dkvk_jendela,glsl_spirv}_switch.cpp; do
    echo "g++ $(basename "$f")"; "${D}g++" $A $I -std=gnu++20 -O2 -DWIINX_GAME_DIR='"Inazuma-Switch"' -c "$f" -o "$OUT/o/$(basename "$f" .cpp).o"
done
"${D}gcc" $A -O2 -c "$MESABO2_DIR/src/elf_stubs.c" -o "$OUT/o/elf_stubs.o"
C="$MESA_SDK/lib/libvulkan.a $P/lib/libexpat.a $MESA_SDK/lib/libzstd.a $P/lib/libz.a $DEVKITPRO/libnx/lib/libnx.a"
"${D}g++" -specs="$DEVKITPRO/libnx/switch.specs" $A -pthread -Wl,-z,notext -Wl,-u,vkGetInstanceProcAddr "$OUT"/o/*.o \
    "$GLSLANG_DIR/lib/libglslang.a" "$GLSLANG_DIR/lib/libglslang-default-resource-limits.a" $C $C -lstdc++ -lm -o "$OUT/Inazuma-Switch.elf"
"$DEVKITPRO/tools/bin/elf2nro" "$OUT/Inazuma-Switch.elf" "$OUT/uji-render.nro"
ls -lh "$OUT"/*.elf "$OUT"/*.nro
