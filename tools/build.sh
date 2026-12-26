#!/usr/bin/env bash
# Terjemahkan dan bangun NRO: tools/build.sh <nx> <hasil> [terjemah]
#   terjemah = berhenti sesudah penerjemahan (memeriksa kode game tanpa kompilasi)
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd); NX=$1; OUT=$2; MODE=${3:-penuh}
: "${DEVKITPRO:=/opt/devkitpro}"; export DEVKITPRO DEVKITA64=$DEVKITPRO/devkitA64
export DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 NuGetAudit=false WarningsNotAsErrors=NU1903
G=$NX/Inazuma-Switch; T=$NX/libdol-nx/tools
rm -rf "$G" "$OUT"; mkdir -p "$OUT"
python3 "$repo/tools/siapkan.py" "$G"
HEAP_MB=${HEAP_MB:-4600} "$T/wiinx-translate" "$G" --threads 2 2>&1 | tee "$OUT/terjemah.log"
du -sh "$G/generated"
[ "$MODE" = terjemah ] && exit 0
# satu pecahan butuh sampai sekitar 2 GB RAM
ram=$(awk '/MemTotal/{print int($2/2000000)}' /proc/meminfo); inti=$(nproc)
JOBS=${JOBS:-$(( ram < inti ? (ram > 0 ? ram : 1) : inti ))}; echo "kompilasi paralel: $JOBS"
export WIINX_SHARD_FLAGS=${WIINX_SHARD_FLAGS:--O2 -g0 -fno-caller-saves -freorder-blocks-algorithm=simple}
source "$NX/vulkan.env"
"$T/wiinx-build" "$G" --skip-translate --aurora "$NX/aurora-wiicompiled" --jobs "$JOBS" 2>&1 | tee "$OUT/build.log"
S=$OUT/switch/Inazuma-Switch; mkdir -p "$S/system/bootstrap" "$OUT/elf"
cp "$G/build/Inazuma-Switch.nro" "$S/"
cp "$NX/libdol-nx/data/dsp/dsp_coef.bin" "$S/system/"
cp -r "$NX/libdol-nx/data/wii/shared2" "$S/system/bootstrap/"
elf=
while IFS= read -r f; do
    [ "$(head -c4 "$f" | tail -c3 | tr -d '\0')" = ELF ] && [ "$(od -An -tu2 -j16 -N2 "$f" | tr -d ' ')" != 1 ] && { elf=$f; break; }
done < <(find "$G/build" -name 'WiiCompiled*' -type f -size +20M)
[ -n "$elf" ] || { echo "ELF tidak ketemu" >&2; exit 1; }
cp "$elf" "$OUT/elf/Inazuma-Switch.elf"
ls -lh "$S" "$OUT/elf"
