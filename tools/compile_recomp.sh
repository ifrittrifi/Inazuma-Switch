#!/usr/bin/env bash
# Kompilasi semua fungsi hasil rekompilasi untuk AArch64.
# Pakai: compile_recomp.sh <dir_functions> <dir_include_runtime> <dir_out> <dir_cache>
# INCREMENTAL=1: objek di cache dipakai ulang bila isi sumber + header + flag + compiler sama.
set -euo pipefail
SRC=$1 INC=$2 OUT=$3 CACHE=$4
# Header WiiCompiled butuh Clang (GCC tidak bisa), jadi: clang dengan sysroot devkitA64
# (meniru scripts/build_recomp_aarch64.sh di Gundam3-Switch).
DKA=${DEVKITPRO:-/opt/devkitpro}/devkitA64
if [ -z "${CXX:-}" ]; then
  command -v clang++ >/dev/null || { apt-get update -qq && apt-get install -y -qq clang >/dev/null; }
  CXX=clang++
  inc=""
  while read -r d; do inc="$inc -isystem $d"; done < <("$DKA/bin/aarch64-none-elf-g++" -E -x c++ - -v </dev/null 2>&1 \
    | sed -n '/#include <...> search starts here:/,/End of search list./p' | grep '^ ' | sed 's/^ //' \
    | grep -vE '/gcc/aarch64-none-elf/[0-9.]+/include(-fixed)?$')
  ARCH="--target=aarch64-none-elf --sysroot=$DKA/aarch64-none-elf -mcpu=cortex-a57+crypto -fPIE -ffunction-sections -femulated-tls -D__SWITCH__ -D_GNU_SOURCE $inc"
fi
AR=${AR:-$DKA/bin/aarch64-none-elf-ar}
ARCH=${ARCH:--fPIE}
FLAGS="$ARCH -std=c++20 -O2 -fno-fast-math -ffp-contract=off -fno-strict-aliasing -w -I$INC -I$SRC"
BUDGET=${BUDGET:-19200}
INCREMENTAL=${INCREMENTAL:-0}
mkdir -p "$OUT/obj" "$OUT/log" "$CACHE"
GLOBAL=$( { "$CXX" --version | head -1; echo "$ARCH -O2 -std=c++20"; sha256sum "$0" | cut -d' ' -f1
  cd "$INC" && find . -type f -print0 | sort -z | xargs -0 sha256sum; cd "$SRC" && find . -name '*.h' -print0 | sort -z | xargs -0 -r sha256sum; } | sha256sum | cut -d' ' -f1)
# precompiled header: mempercepat ribuan file yang memakai header yang sama
if [ -f "$INC/guest_abi/guest_abi.h" ]; then
  mkdir -p "$OUT/pch"
  printf '#include "guest_abi/guest_abi.h"\n' > "$OUT/pch/ina_pch.h"
  if $CXX $FLAGS -x c++-header "$OUT/pch/ina_pch.h" -o "$OUT/pch/ina.pch" 2> "$OUT/log/pch.log"; then
    FLAGS="$FLAGS -include-pch $OUT/pch/ina.pch"
  else
    { echo "summary header utama gagal dikompilasi"; head -n 40 "$OUT/log/pch.log"; } | tee "$OUT/report.txt"; exit 1
  fi
fi
export CXX FLAGS OUT CACHE GLOBAL INCREMENTAL
one() {
  f=$1; n=$(basename "$f" .cpp)
  k=$( { echo "$GLOBAL"; cat "$f"; } | sha256sum | cut -d' ' -f1)
  if [ "$INCREMENTAL" = 1 ] && [ -f "$CACHE/$k.o" ]; then cp "$CACHE/$k.o" "$OUT/obj/$n.o"; echo "$n" >> "$OUT/reused.txt"; return 0; fi
  if $CXX $FLAGS -c "$f" -o "$OUT/obj/$n.o" 2> "$OUT/log/$n.log"; then
    cp "$OUT/obj/$n.o" "$CACHE/$k.o"; rm -f "$OUT/log/$n.log"
  else echo "$n" >> "$OUT/failed.txt"; fi
}
export -f one
: > "$OUT/failed.txt"; : > "$OUT/reused.txt"
total=$(find "$SRC" -name '*.cpp' | wc -l)
[ "$total" -gt 0 ] || { echo "tidak ada file .cpp di $SRC"; exit 1; }
rc=0
find "$SRC" -name '*.cpp' -print0 | sort -z | timeout "$BUDGET" xargs -0 -P"$(nproc)" -I{} bash -c 'one "$1"' _ {} || rc=$?
done_n=$(find "$OUT/obj" -name '*.o' | wc -l); failed=$(wc -l < "$OUT/failed.txt")
{
  echo "summary total=$total ok=$done_n gagal=$failed dari_cache=$(wc -l < "$OUT/reused.txt")"
  [ "$rc" = 124 ] && echo "summary batas waktu habis; jalankan no-cache-build untuk melanjutkan"
  head -n 10 "$OUT/failed.txt" | while read -r n; do echo "===== $n"; grep -m5 -A3 'error' "$OUT/log/$n.log" || head -n 15 "$OUT/log/$n.log"; done
} | tee "$OUT/report.txt"
[ "$done_n" = "$total" ] || exit 1
find "$OUT/obj" -name '*.o' | sort > "$OUT/objects.rsp"
"$AR" rcs "$OUT/libina_recomp.a" "@$OUT/objects.rsp"
ls -lh "$OUT/libina_recomp.a"
