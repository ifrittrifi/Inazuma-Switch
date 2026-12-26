#!/usr/bin/env bash
# Jalankan ELF Switch di qemu: sim/jalankan.sh <sd> <berkas tombol> <detik>. Dari basara-3-nx (tools/tests/pc-run).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); libnx=/opt/devkitpro/libnx; o=$1/pcrun; mkdir -p "$o/inc/sys"
printf '#pragma once\n#include <stdint.h>\ntypedef uint32_t _LOCK_T;\ntypedef struct { _LOCK_T lock; uint32_t thread_tag; uint32_t counter; } _LOCK_RECURSIVE_T;\ntypedef uint32_t _COND_T;\n' > "$o/inc/sys/lock.h"
gcov=$(ls /opt/devkitpro/devkitA64/lib/gcc/aarch64-none-elf/*/libgcov.a | tail -1)
aarch64-linux-gnu-g++ -std=gnu++20 -O2 -g -no-pie -pthread -fno-omit-frame-pointer -U_FORTIFY_SOURCE -w -D__SWITCH__ \
    -I"$o/inc" -isystem "$libnx/include" "$here/pcrun.cpp" -Wl,-u,__gcov_info_to_gcda "$gcov" -ldl -o "$o/pcrun"
PCRUN_FILES=1 timeout -s KILL "$3" qemu-aarch64 "$o/pcrun" "$1/Inazuma-Switch.elf" "$1" "$2" || echo "selesai, kode $?"
