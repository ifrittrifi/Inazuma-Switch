#!/data/data/com.termux/files/usr/bin/bash
# Tahap 3 data simulasi: font kedua dan file menu yang dimuat di luar paket.
set -eu
DISC="${DISC:-/storage/emulated/0/Inazuma-Switch/disc}"
OUT="${OUT:-/storage/emulated/0/Download}"
command -v python >/dev/null || { echo "GAGAL: jalankan dulu: pkg install -y python"; exit 1; }
[ -f "$DISC/.lengkap" ] || { echo "GAGAL: folder $DISC tidak ada. Jalankan lagi ambil_uji.sh"; exit 1; }
rm -f "$OUT"/uji_3.zip*
python - "$DISC/files" "$OUT" <<'P'
import os, struct, sys, zipfile
src, out = sys.argv[1:]; BAGIAN = 20 << 20
ARSIP = ("grp.bin", "scn.bin", "scn_sh.bin", "ui.bin")
DAFTAR = [(ARSIP[int(a)], int(b, 16), int(c, 16)) for a, b, c in (x.split(":") for x in "1:b6d0000:73c000 2:b900000:c000 2:bd60000:4000 3:170000:b4000 3:284000:8000 3:2ec000:18000 3:3fc000:18000 3:508000:8000 3:894000:4000 3:8ac000:8000 3:910000:4000 3:a54000:8000 3:a90000:4000 3:a9c000:4000 3:aa4000:c000 3:ad4000:4000 3:b54000:4000 3:bec000:4000 3:bfc000:4000 3:c64000:8000 3:d68000:8000 3:d8c000:c000 3:da8000:4000 3:dd4000:8000 3:e40000:4000 3:e9c000:4000 3:ea4000:4000 3:ebc000:c000 3:f58000:4000 3:f64000:4000 3:fdc000:4000 3:1110000:4000 3:1120000:4000 3:114c000:8000 3:1160000:4000 3:1198000:4000 3:11cc000:10000 3:122c000:4000 3:1494000:4000 3:14b4000:4000 3:14d4000:10000 3:14e8000:4000 3:1504000:4000 3:152c000:4000 3:15c4000:8000 3:1670000:4000 3:169c000:4000 3:16a8000:4000 3:16f8000:24000 3:1744000:4000 3:1758000:4000 3:1768000:4000 3:178c000:4000 3:1798000:4000 3:17a4000:4000 3:17cc000:4000 3:1808000:4000 3:186c000:4000 3:1de4000:4000 3:1dec000:c000 3:1ef8000:690000 3:2590000:4000 3:260c000:8000 3:27e0000:74000 3:28c8000:4000 3:2948000:4000 3:2954000:4000 3:29f0000:4000 3:2b48000:40000 3:2b90000:4000 3:2b9c000:1310000 3:430c000:e8000 3:44e4000:10000 3:4554000:14000 3:4580000:c000 3:4598000:28000 3:45f0000:8000 3:4600000:4000 3:4678000:8000 3:46e8000:c000 3:4748000:4000 3:4760000:18000 3:47d8000:18000 3:48b0000:4000 3:4978000:4000 3:4980000:8000 3:4994000:38000 3:49e4000:c000 3:4a6c000:8000 3:4af8000:9c000 3:4be4000:2c000 3:4c78000:1c000 3:4ca4000:4000 3:4e90000:8000 3:4ea8000:8000 3:4eec000:4000 3:4f4c000:c000 3:4f90000:14000 3:5014000:4000 3:506c000:c000 3:5080000:4000 3:508c000:4000 3:5098000:4000 3:50a8000:c000 3:50c0000:14000 3:515c000:8000 3:51b4000:4000 3:51bc000:8000 3:51c8000:8000 3:51d4000:8000 3:51e0000:4000 3:524c000:c000 3:52ac000:4000 3:52e0000:4000 3:531c000:38000 3:5508000:18000 3:5690000:4000 3:573c000:4000 3:58b8000:54000 3:5918000:4000 3:5998000:4000 3:5a28000:4000 3:5ba8000:14000".split())]
def buka(f): return open(os.path.join(src, f), "rb")
tmp = os.path.join(out, "uji_3.zip"); z = zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9)
def kumpul(nama, potongan):     # nama.txt: file<TAB>offset<TAB>panjang, berurutan dengan isi nama.bin
    daftar = []
    with z.open(nama + ".bin", "w", force_zip64=True) as w:
        for f, o, n in potongan:
            with buka(f) as h: h.seek(o); b = h.read(n)
            if len(b) != n: sys.exit("GAGAL: %s kurang di %d" % (f, o))
            w.write(b); daftar.append("%s\t%d\t%d" % (f, o, n))
    z.writestr(nama + ".txt", "\n".join(daftar) + "\n"); return len(daftar)
print("potongan:", kumpul("tambahan", DAFTAR))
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
echo "SELESAI. Kirim semua file ini:"; ls -lh "$OUT"/uji_3.zip*
