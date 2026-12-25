#!/usr/bin/env python3
"""Susun folder proyek toolkit: siapkan.py <nx>/Inazuma-Switch"""
import hashlib, json, re, shutil, struct, sys
from pathlib import Path
import gabung_mod

repo, out = Path(__file__).resolve().parent.parent, Path(sys.argv[1])


def salin(a, b):    # hanya bila isinya berubah, supaya kompilasi ulang tidak perlu
    if not b.exists() or a.read_bytes() != b.read_bytes():
        b.parent.mkdir(parents=True, exist_ok=True); shutil.copy(a, b)


for f in ("boot.bin", "bi2.bin", "fst.bin", "apploader.img"): salin(repo/"game/sys"/f, out/"disc/sys"/f)
salin(repo/"game/tmd.bin", out/"disc/tmd.bin")
dol, entries, *_ = gabung_mod.main(repo/"game", out/"disc/sys/main.dol", out/"functions.map")

# Tujuan bl yang bukan awal simbol (pintu masuk _savegpr_NN dan kawan-kawan) juga awal fungsi.
peta = {int(l.split()[0], 16): l.split()[1] for l in open(out/"functions.map")}
tambah = set()
for lo, hi in (gabung_mod.INIT, gabung_mod.TEXT):
    for a in range(lo, hi & ~3, 4):
        w = dol.rd(a)
        if w >> 26 == 18 and w & 1:
            t = gabung_mod.branch(w, a)
            if t not in peta and (lo <= t < hi or gabung_mod.TEXT[0] <= t < gabung_mod.TEXT[1]): tambah.add(t)
for t in tambah: peta[t] = "masuk_%x" % t
(out/"functions.map").write_text("".join(f"{a:08x} {n}\n" for a, n in sorted(peta.items())))
print(f"peta: {len(peta)} awal fungsi ({len(tambah)} pintu masuk tambahan)")

arena = next(a for a, n in entries.items() if n == "xt_loader_done") + 32
boot = (repo/"port/native/inazuma_boot.cpp").read_text()
if int(re.search(r"kArenaLo = (0x[0-9A-F]+)u", boot)[1], 16) != arena: sys.exit(f"kArenaLo harus 0x{arena:08X}")

sha = hashlib.sha256((out/"disc/sys/main.dol").read_bytes()).hexdigest()
teks = (repo/"port/recomp.yml").read_text().replace("@SHA256@", sha)
(out/"recomp.yml").write_text(teks)
bind = json.loads((repo/"port/bindings.json").read_text())
(out/"bindings.json").write_text(json.dumps(bind, indent=1, sort_keys=True))
for f in ("globals.json", "nro.ini", "link_libraries.txt", "icon.jpg"):
    if (repo/"port"/f).exists(): salin(repo/"port"/f, out/f)
lama = {"native_bindings.cpp", "wiinx_bindings.cpp", "guest_globals.cpp"}
for f in (out/"native").glob("*.cpp"):
    if f.name not in lama and not (repo/"port/native"/f.name).exists(): f.unlink()
for f in (repo/"port/native").glob("*"): salin(f, out/"native"/f.name)
print("proyek siap:", out)
