#!/usr/bin/env bash
# Bangun simulasi boot x86-64. Lingkungan: MINE, WC, OUT (berisi libina_recomp.a).
set -euo pipefail
: "${MINE:?}" "${WC:?}" "${OUT:?}"
O=$OUT/rt
mkdir -p "$O"
CXX="clang++ -march=x86-64-v3 -std=gnu++17 -O1 -fno-fast-math -ffp-contract=off -fno-strict-aliasing -w -DVK_NO_PROTOTYPES -I$WC/runtime/include -I$MINE/runtime"
for f in "$MINE/runtime/guest.cpp" "$MINE/runtime/memory.cpp" "$MINE/runtime/gx.cpp" "$MINE/runtime/config.cpp" "$MINE/runtime/gpu.cpp" "$MINE/runtime/shader_gx.cpp" "$MINE/runtime/fiber.cpp" "$MINE/sim/host.cpp" "$MINE/sim/layar.cpp" \
         "$WC/runtime/src/ppc_helpers.cpp" "$WC/runtime/src/ppc_quantized.cpp" "$WC/runtime/src/fpu_helpers.cpp"; do
  echo "clang $(basename "$f")"; $CXX -c "$f" -o "$O/$(basename "$f" .cpp).o"
done
LIB=$OUT/libina_recomp.a
nm --defined-only "$LIB" | awk '$2=="T" && $3 ~ /^func_[0-9A-F]+$/ && length($3)==13 {print substr($3,6)}' | sort -u > "$O/funcs.txt"
{
  echo '#include <stdint.h>'
  echo 'struct CpuContext; struct RegEntry { uint32_t address; void (*fn)(CpuContext *); };'
  sed 's/.*/extern "C" void func_&(CpuContext *);/' "$O/funcs.txt"
  echo 'extern const RegEntry g_regTable[]; const RegEntry g_regTable[] = {'
  sed 's/.*/{0x&u, func_&},/' "$O/funcs.txt"
  echo '};'
  echo "extern const uint32_t g_regCount; const uint32_t g_regCount = $(wc -l < "$O/funcs.txt");"
} > "$O/reg_table.cpp"
$CXX -c "$O/reg_table.cpp" -o "$O/reg_table.o"
AR=ar NM=nm OBJCOPY=objcopy
# SelectThread membaca memori lewat tabel kosong (lihat memory.cpp), sisanya lewat jalur cepat
"$AR" p "$LIB" func_80290950.o > "$O/sched.o"
"$OBJCOPY" --redefine-sym _ZN12MemoryInline22g_fullReadablePageBiasE=ina_sched_bias "$O/sched.o"
"$NM" -u "$O/sched.o" | grep -q ina_sched_bias || { echo "penjadwal tidak memakai tabel bias: idle tidak terdeteksi"; exit 1; }
WRAP=""
for a in $(grep -hoE '^(TRACE|SKIP)\([0-9A-F]+|__wrap_func_[0-9A-F]{8}' "$MINE/runtime/hooks.inc" "$MINE/sim/uji.inc" | grep -oE '[0-9A-F]{8}$'); do
  WRAP="$WRAP -Wl,--wrap=func_$a"
done
clang++ -fuse-ld=lld -rdynamic -pthread $WRAP "$O"/*.o "$LIB" -lm -ldl -o "$OUT/sim"
ls -lh "$OUT/sim"
