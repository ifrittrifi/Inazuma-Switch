#!/usr/bin/env python3
"""Siapkan sumber hasil rekompilasi untuk dikompilasi: pecah.py <dir pecahan translator> <dir runtime> <dir keluaran> [berkas hook lain]

Translator (--emit-build-shards) mengumpulkan fungsi per berkas besar yang saling memanggil langsung. Fungsi yang
dikaitkan runtime (hooks.inc) dan penjadwal harus tetap lewat linker (--wrap / objcopy), jadi dikeluarkan ke berkas
sendiri dan pemanggilnya dikembalikan ke panggilan biasa.
"""
import re
import sys
from pathlib import Path

src, runtime, out = map(Path, sys.argv[1:4])
kait = {"80290950"}                                    # SelectThread, lihat switch_build.sh
for f in [*runtime.glob("*.inc"), *map(Path, sys.argv[4:])]:
    for a, b in re.findall(r"^(?:TRACE|SKIP|ASLI)\(([0-9A-F]{8})|__wrap_func_([0-9A-F]{8})", f.read_text(), re.M): kait.add(a or b)
out.mkdir(parents=True, exist_ok=True)
for f in out.glob("*.cpp"): f.unlink()
panggil = re.compile(r"MKW_STATIC_TRANSLATED_(?:GUARDED_)?CALL\(0x([0-9A-Fa-f]{8})u, [^()]*(?:\([^()]*\))?, ctx(?:, 0x[0-9A-Fa-f]+u)?\)")
sifat = re.compile(r"^MKW_TRANSLATED_(?:BODY_)?TRAIT\(([0-9A-F]{8}),.*\n", re.M)
n = sisa = 0
for f in sorted(src.glob("base_*/shard_*.cpp")):
    teks = f.read_text()
    t = f.with_name(f.stem + "_traits.h").read_text().replace("#pragma once\n", "")
    t = sifat.sub(lambda m: "" if m[1] in kait else m[0], t)
    teks = teks.replace(f'#include "{f.stem}_traits.h"', t)

    def ganti(m):
        global sisa
        if m[1].upper() not in kait: return m[0]
        sisa += 1
        return f"InvokeDirectCpu<0x{m[1]}u>(ctx)"
    teks = panggil.sub(ganti, teks)
    bagian = re.split(r'(?=^#line 1 "[^"]+"\n)', teks, flags=re.M)
    kepala, akhir = bagian[0], "#undef MKW_STATIC_TRANSLATED_CALL"
    isi = []
    for b in bagian[1:]:
        a = re.match(r'#line 1 "func_([0-9A-F]{8})\.cpp"', b)
        if not a: sys.exit(f"pecah: nama fungsi tidak dikenal di {f.name}: {b[:60]!r}")
        n += 1
        if a[1] in kait: (out/f"func_{a[1]}.cpp").write_text(kepala + b.split(akhir)[0])
        else: isi.append(b.split(akhir)[0])
    if isi: (out/f.name).write_text(kepala + "".join(isi))
print(f"pecah: {n} fungsi, {len(list(out.glob('shard_*')))} berkas besar, {len(list(out.glob('func_*')))} fungsi terkait, {sisa} panggilan terkait")
