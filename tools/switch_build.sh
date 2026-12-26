#!/usr/bin/env bash
# Dijalankan di image devkitpro/devkita64.
#   switch_build.sh runtime   : kompilasi runtime + MesaBO2 (cepat, dijalankan lebih dulu)
#   switch_build.sh link      : gabungkan dengan libina_recomp.a menjadi Inazuma-Switch.nro
# OUT/romfs/main.dol = main.dol gabungan (tools/gabung_mod.py).
# Lingkungan: MINE (repo ini), WC (WiiCompiled), MB (MesaBO2-Switch), MESA_SDK, OUT
set -euo pipefail
: "${MINE:?}" "${WC:?}" "${MB:?}" "${MESA_SDK:?}" "${OUT:?}"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
DKA=$DEVKITPRO/devkitA64
GCC=$DKA/bin/aarch64-none-elf-gcc
GXX=$DKA/bin/aarch64-none-elf-g++
NM=$DKA/bin/aarch64-none-elf-nm
AR=$DKA/bin/aarch64-none-elf-ar
OBJCOPY=$DKA/bin/aarch64-none-elf-objcopy
O=$OUT/rt
mkdir -p "$O"
ARCH="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -D__SWITCH__"
HOSTINC="-I$MINE/runtime -I$MB/include -I$MESA_SDK/include -I$DEVKITPRO/libnx/include"

case "${1:?runtime|link}" in
runtime)
  VERSI=${GITHUB_SHA:-lokal}; VERSI=${VERSI:0:7}
  dkp-pacman -S --needed --noconfirm switch-zlib switch-libexpat >/dev/null
  command -v clang++ >/dev/null || { apt-get update -qq && apt-get install -y -qq clang >/dev/null; }
  inc=""
  while read -r d; do inc="$inc -isystem $d"; done < <("$GXX" -E -x c++ - -v </dev/null 2>&1 \
    | sed -n '/#include <...> search starts here:/,/End of search list./p' | grep '^ ' | sed 's/^ //' \
    | grep -vE '/gcc/aarch64-none-elf/[0-9.]+/include(-fixed)?$')
  CLANG="clang++ --target=aarch64-none-elf --sysroot=$DKA/aarch64-none-elf -mcpu=cortex-a57+crypto -fPIE -ffunction-sections -femulated-tls -D__SWITCH__ -D_GNU_SOURCE $inc -std=gnu++17 -O1 -fno-fast-math -ffp-contract=off -fno-strict-aliasing -w -I$WC/runtime/include -I$MINE/runtime"
  for f in "$MINE/runtime/guest.cpp" "$MINE/runtime/memory.cpp" "$WC/runtime/src/ppc_helpers.cpp" \
           "$WC/runtime/src/ppc_quantized.cpp" "$WC/runtime/src/fpu_helpers.cpp"; do
    # semuanya jalur panas: akses memori, pencampur suara, matematika paired-single
    echo "clang $(basename "$f")"; $CLANG -O3 -c "$f" -o "$O/$(basename "$f" .cpp).o"
  done
  for f in "$MINE/runtime/main.cpp" "$MINE/runtime/gx.cpp" "$MINE/runtime/gpu.cpp" "$MINE/runtime/shader_gx.cpp" "$MINE/runtime/config.cpp" "$MINE/runtime/fiber.cpp" "$MB/src/mesabo2.cpp"; do
    echo "g++ $(basename "$f")"; $GXX $ARCH $HOSTINC -std=gnu++17 -O3 -DVK_NO_PROTOTYPES -DINA_VERSI="$VERSI" -c "$f" -o "$O/$(basename "$f" .cpp).o"
  done
  for f in "$MINE/runtime/emutls.c" "$MB/src/elf_stubs.c"; do
    echo "gcc $(basename "$f")"; $GCC $ARCH $HOSTINC -O2 -c "$f" -o "$O/$(basename "$f" .c).o"
  done
  echo "$CLANG" > "$O/clang.cmd"
  ;;
link)
  LIB=$OUT/libina_recomp.a
  # tabel semua fungsi untuk panggilan tidak langsung
  "$NM" --defined-only "$LIB" | awk '$2=="T" && $3 ~ /^func_[0-9A-F]+$/ && length($3)==13 {print substr($3,6)}' | sort -u > "$O/funcs.txt"
  {
    echo '#include <stdint.h>'
    echo 'struct CpuContext; struct RegEntry { uint32_t address; void (*fn)(CpuContext *); };'
    sed 's/.*/extern "C" void func_&(CpuContext *);/' "$O/funcs.txt"
    echo 'extern const RegEntry g_regTable[]; const RegEntry g_regTable[] = {'
    sed 's/.*/{0x&u, func_&},/' "$O/funcs.txt"
    echo '};'
    echo "extern const uint32_t g_regCount; const uint32_t g_regCount = $(wc -l < "$O/funcs.txt");"
  } > "$O/reg_table.cpp"
  $GXX $ARCH -std=gnu++17 -O1 -c "$O/reg_table.cpp" -o "$O/reg_table.o"
  # SelectThread membaca memori lewat tabel kosong (lihat memory.cpp), sisanya lewat jalur cepat
  "$AR" p "$LIB" func_80290950.o > "$O/sched.o"
  "$OBJCOPY" --redefine-sym _ZN12MemoryInline22g_fullReadablePageBiasE=ina_sched_bias "$O/sched.o"
  "$NM" -u "$O/sched.o" | grep -q ina_sched_bias || { echo "penjadwal tidak memakai tabel bias: idle tidak terdeteksi"; exit 1; }
  WRAP=""
  for a in $(grep -oE '^(TRACE|SKIP)\([0-9A-F]+|__wrap_func_[0-9A-F]{8}' "$MINE/runtime/hooks.inc" | grep -oE '[0-9A-F]{8}$'); do
    grep -qx "$a" "$O/funcs.txt" || { echo "hook menunjuk fungsi yang tidak ada: $a"; exit 1; }
    WRAP="$WRAP -Wl,--wrap=func_$a"
  done
  CHAIN="$MESA_SDK/lib/libvulkan.a $DEVKITPRO/portlibs/switch/lib/libexpat.a $MESA_SDK/lib/libzstd.a $DEVKITPRO/portlibs/switch/lib/libz.a $DEVKITPRO/libnx/lib/libnx.a"
  $GXX -specs=$DEVKITPRO/libnx/switch.specs $ARCH -pthread -Wl,-z,notext -Wl,-u,vkGetInstanceProcAddr $WRAP \
    "$O"/*.o "$LIB" $CHAIN $CHAIN -lstdc++ -lm -o "$OUT/Inazuma-Switch.elf"
  "$DEVKITPRO/tools/bin/nacptool" --create "Inazuma Eleven GO Strikers 2013" ifrittrifi 0.0.2 "$OUT/Inazuma-Switch.nacp"
  cp "$MINE/runtime/shader_awal.bin" "$OUT/romfs/"      # shader yang sudah dikenal, disiapkan sejak game dibuka
  "$DEVKITPRO/tools/bin/elf2nro" "$OUT/Inazuma-Switch.elf" "$OUT/Inazuma-Switch.nro" --nacp="$OUT/Inazuma-Switch.nacp" --icon="$MINE/icon.jpg" --romfsdir="$OUT/romfs"
  "$NM" -n -C --defined-only "$OUT/Inazuma-Switch.elf" | gzip > "$OUT/Inazuma-Switch.map.gz"
  ls -lh "$OUT/Inazuma-Switch.nro"
  ;;
esac
