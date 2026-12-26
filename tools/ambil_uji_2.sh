#!/data/data/com.termux/files/usr/bin/bash
# Tahap 2 data simulasi: potongan untuk layar awal, menu dan satu pertandingan.
set -eu
DISC="${DISC:-/storage/emulated/0/Inazuma-Switch/game}"
OUT="${OUT:-/storage/emulated/0/Download}"
command -v python >/dev/null || { echo "GAGAL: jalankan dulu: pkg install -y python"; exit 1; }
[ -f "$DISC/.lengkap" ] || { echo "GAGAL: folder $DISC tidak ada. Jalankan lagi ambil_uji.sh"; exit 1; }
rm -f "$OUT"/uji_2.zip*
python - "$DISC/files" "$OUT" <<'P'
import os, struct, sys, zipfile
src, out = sys.argv[1:]; BAGIAN = 20 << 20
PAKET = [int(x, 16) for x in "18001 18003 18004 18005 18007 18009 1800a 1800c 1800f 18011 18013 18015 18017 18019 1801a 1801b 1801d 1801f 18022 18024 18026 1802a 1802c 1802e 18030 18034 18035 18037 18038 1803a 1803b 180c0 180c1 180c2 180d0 180d1 180d3 180d4 180d5 180d6 180d7 180d8 180da 180db 180dc 1818b 1818c 1c000 1c001 20001 20003 2000f 20101 20103 2010f 28000 3f000 3f001 3f002 3f003 3f004 3f005 40001 4000d 3e0003 3e0005 3e0011 3e0040 3f0000 3f0001 3f0002 3f0004 3f0005 3f0006 3f000a 3f0011 3f0012 3f0017 3f0018 3f001f 3f0020 3f0021 3f0022 3f0025 3f0027".split()]
GRUP = [tuple(map(int, x.split("+"))) for x in "4527360+2112 4626048+5216 6175936+13376 8850368+36032 12273728+36736 15939840+3744 18091584+2848 18995776+2848 19989344+2848 20635872+2848 21208576+416 21517376+2400 23008864+1472 23523968+224 23547872+3968 24156896+2912 24828800+5952 25875296+1600".split()]
def buka(f): return open(os.path.join(src, f), "rb")
tmp = os.path.join(out, "uji_2.zip"); z = zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9)
def kumpul(nama, potongan):     # nama.txt: file<TAB>offset<TAB>panjang, berurutan dengan isi nama.bin
    daftar = []
    with z.open(nama + ".bin", "w", force_zip64=True) as w:
        for f, o, n in potongan:
            with buka(f) as h: h.seek(o); b = h.read(n)
            if len(b) != n: sys.exit("GAGAL: %s kurang di %d" % (f, o))
            w.write(b); daftar.append("%s\t%d\t%d" % (f, o, n))
    z.writestr(nama + ".txt", "\n".join(daftar) + "\n"); return len(daftar)
with buka("mcb0.bln") as h: t = h.read()
P = {}
for i in range(0, len(t) - 11, 12):
    n, o, s = struct.unpack_from("<3I", t, i)
    if n == 0: break
    P[n] = (o, s)
def isi():
    ada = set()
    with buka("mcb1.bln") as h:
        for n in PAKET:
            p, s = P[n]; akhir = p + s
            while p + 4 <= akhir:
                h.seek(p); b = h.read(12); a = struct.unpack_from("<I", b)[0]
                if a == 0x7FFF: break
                _, q, m = struct.unpack("<3I", b)
                if (a, q) not in ada: ada.add((a, q)); yield "mcb1.bln", p + 12, m
                p += 12 + (m + 3 & ~3)
print("paket:", len(PAKET), "potongan:", kumpul("paket", isi()))
kumpul("lain", [("movie/IEGS_OP_Wii_wide.mo", 0, 2 << 20), ("movie/IEGS_OP_Wii_normal.mo", 0, 2 << 20)]
       + [("InazmaWii.brsar", o, n) for o, n in GRUP])
def stream():
    d = os.path.join(src, "stream")
    for f in sorted(os.listdir(d)):
        if f.lower().endswith(".brstm"):
            with open(os.path.join(d, f), "rb") as h: k = h.read(64)
            if k[:4] == b"RSTM": yield "stream/" + f, 0, struct.unpack_from(">I", k, 0x20)[0] + 32
print("stream:", kumpul("stream", stream()))
z.close(); n = os.path.getsize(tmp)
if n > BAGIAN + (4 << 20):
    with open(tmp, "rb") as h:
        i = 1
        while True:
            b = h.read(BAGIAN)
            if not b: break
            open("%s.%03d" % (tmp, i), "wb").write(b); i += 1
    os.remove(tmp)
print("total: %.1f MB" % (n / 1e6))
P
echo "SELESAI. Kirim semua file ini:"; ls -lh "$OUT"/uji_2.zip*
