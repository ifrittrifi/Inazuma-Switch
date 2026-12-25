#!/usr/bin/env python3
"""Susun disc tiruan dari data uji: susun_uji.py <folder data uji> <disc>

<folder data uji>: isi uji_1.zip dan uji_2.zip (utuh/, kepala/, isi_mcb1.txt, paket.*, lain.*, stream.*).
Yang tidak ada diisi nol (file jarang) berukuran asli; <disc>/ada.txt mencatat rentang yang berisi data asli.
"""
import shutil, struct, sys
from pathlib import Path

src, disc = Path(sys.argv[1]), Path(sys.argv[2])
repo = Path(__file__).resolve().parent.parent
f_ = disc/"files"; f_.mkdir(parents=True, exist_ok=True)
(disc/"sys").mkdir(exist_ok=True)
for f in (repo/"game/sys").iterdir(): shutil.copy(f, disc/"sys"/f.name)
ada = {}
buka = {}


def tulis(nama, o, b):
    if nama not in buka: buka[nama] = open(f_/nama, "r+b")
    buka[nama].seek(o); buka[nama].write(b); ada.setdefault(nama, []).append((o, len(b)))
    if len(buka) > 200: buka.pop(next(iter(buka))).close()


for l in open(repo/"game/daftar_file.txt", encoding="utf-8"):
    z, p = l.rstrip("\n").split("\t"); p = disc/p; p.parent.mkdir(parents=True, exist_ok=True)
    with open(p, "wb") as h: h.truncate(int(z))
for f in (src/"utuh").rglob("*"):
    if f.is_file(): tulis(str(f.relative_to(src/"utuh")), 0, f.read_bytes())
for f in (repo/"game/files").rglob("*"):
    if f.is_file(): tulis(str(f.relative_to(repo/"game/files")), 0, f.read_bytes())
for f in (src/"kepala").iterdir(): tulis(f.name, 0, f.read_bytes())

ARSIP = ("grp.bin", "scn.bin", "scn_sh.bin", "ui.bin", "dat.bin")
paket, isi, punya = [], {}, {}
for l in open(src/"isi_mcb1.txt"):
    k = l.split()
    if k[0] == "P": paket.append((int(k[1], 16), int(k[2], 16), int(k[3], 16), [])); continue
    a, q, n, p = (int(x, 16) for x in k); paket[-1][3].append((a, q, n, p)); isi[p] = (a, q, n)


def bagian(nama):
    if not (src/(nama + ".txt")).exists(): return
    with open(src/(nama + ".bin"), "rb") as h:
        for l in open(src/(nama + ".txt"), encoding="utf-8"):
            f, o, n = l.rstrip("\n").split("\t"); b = h.read(int(n))
            if len(b) != int(n): sys.exit(nama + ".bin terpotong")
            yield f, int(o), b


for nama in ("paket", "lain", "stream", "tambahan"):
    for f, o, b in bagian(nama):
        if f == "mcb1.bln" and o in isi:
            a, q, n = isi[o]; punya[a, q] = b
            if a != 4: tulis(ARSIP[a], q, b)      # isi paket = salinan isi arsip
        else: tulis(f, o, b)
lengkap = []
for i, o, s, daftar in paket:
    if not all((a, q) in punya for a, q, n, p in daftar): continue
    akhir = o
    for a, q, n, p in daftar:
        tulis("mcb1.bln", p - 12, struct.pack("<3I", a, q, n) + punya[a, q]); akhir = p + (n + 3 & ~3)
    tulis("mcb1.bln", akhir, struct.pack("<I", 0x7FFF)); lengkap.append(i)
for h in buka.values(): h.close()
with open(disc/"ada.txt", "w", encoding="utf-8") as h:
    for f, r in sorted(ada.items()):
        for o, n in sorted(set(r)): h.write(f"{f}\t{o}\t{n}\n")
(disc/"paket.txt").write_text(" ".join("%x" % i for i in lengkap))
print("paket lengkap:", len(lengkap), "file berisi data:", len(ada))
