#!/data/data/com.termux/files/usr/bin/bash
# Tahap 1 data simulasi: daftar isi arsip + file kecil -> 1 zip. ISO dan hasil ekstrak tidak diubah.
set -eu
D="/storage/emulated/0/download/1DMP/Compressed/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11]"
ISO="${ISO:-$D/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11].iso}"
DISC="${DISC:-/storage/emulated/0/Inazuma-Switch/game}"
OUT="${OUT:-/storage/emulated/0/Download/uji_1.zip}"
NOD_URL="${NOD_URL:-https://github.com/encounter/nod/releases/download/v2.0.0-alpha.12/nodtool-linux-aarch64}"
NOD_SHA="${NOD_SHA:-33e801c0e4aee7e714ad84e89521f50e2f79005571b9d4779b695e44ea21ff99}"
for c in curl python; do command -v $c >/dev/null || { echo "GAGAL: jalankan dulu: pkg install -y curl python"; exit 1; }; done
rm -f "$OUT"
if [ ! -f "$DISC/.lengkap" ]; then
  [ -r "$ISO" ] || { echo "GAGAL: ISO tidak terbaca"; exit 1; }
  rm -rf "$DISC"; mkdir -p "$DISC"
  free=$(df -Pk "$DISC" | awk 'NR==2{print $4}')
  [ "$free" -gt 4400000 ] || { echo "GAGAL: butuh 4,4 GB kosong"; exit 1; }
  echo "[1/2] Ekstrak disc ke $DISC (beberapa menit)"
  curl -fsSL -o "$HOME/.nod" "$NOD_URL"
  echo "$NOD_SHA  $HOME/.nod" | sha256sum -c - >/dev/null || { echo "GAGAL: unduhan rusak, ulangi"; exit 1; }
  chmod +x "$HOME/.nod"; "$HOME/.nod" extract -q "$ISO" "$DISC"; rm -f "$HOME/.nod"
  touch "$DISC/.lengkap"
fi
echo "[2/2] Buat zip"
python - "$DISC/files" "$OUT" <<'P'
import os, struct, sys, zipfile
src, out = sys.argv[1:]
z = zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED)
def baca(f, o, n):
    with open(os.path.join(src, f), "rb") as h: h.seek(o); return h.read(n)
utuh = ["dat.bin", "mcb0.bln", "Playlist.bin", "save.sav", "strap.bin", "opening.bnr", "InazumaWii.dlf",
        "movie/L5_logo_normal.mo", "movie/L5_logo_wide.mo"]
utuh += ["HomeButton2/" + f for f in ("HomeButtonSe.arc", "SpeakerSe.arc", "config.txt", "home.csv", "home_nosave.csv",
                                      "homeBtn.arc", "homeBtn_ENG.arc", "homeBtnIcon.tpl")]
for f in utuh: z.write(os.path.join(src, f), "utuh/" + f)
# kepala arsip: 0x14 byte + 4 byte per file
for f in ("grp.bin", "scn.bin", "scn_sh.bin", "ui.bin"):
    k = baca(f, 0, 4); n = min(struct.unpack(">I", k)[0], struct.unpack("<I", k)[0])
    if not 0 < n < 100000: sys.exit("GAGAL: kepala " + f + " tidak dikenal: " + k.hex())
    z.writestr("kepala/" + f, baca(f, 0, 0x14 + 4 * n + 2048))
# suara: semua sebelum bagian FILE
k = baca("InazmaWii.brsar", 0, 64)
if k[:4] != b"RSAR": sys.exit("GAGAL: brsar tidak dikenal")
z.writestr("kepala/InazmaWii.brsar", baca("InazmaWii.brsar", 0, struct.unpack_from(">I", k, 0x20)[0] + 64))
# daftar isi tiap paket di mcb1.bln (tanpa isinya)
t = baca("mcb0.bln", 0, 1 << 20); besar = os.path.getsize(os.path.join(src, "mcb1.bln")); baris = []; paket = 0
with open(os.path.join(src, "mcb1.bln"), "rb") as h:
    for i in range(0, len(t) - 11, 12):
        nid, o, s = struct.unpack_from("<3I", t, i)
        if nid == 0: break
        paket += 1; baris.append("P %x %x %x" % (nid, o, s))
        if o + s > besar: baris.append("! di luar file"); continue
        p = o
        while p + 4 <= o + s:
            h.seek(p); b = h.read(12); a = struct.unpack_from("<I", b)[0]
            if a == 0x7FFF: break
            if len(b) < 12 or a > 9: baris.append("! %x %s" % (p, b.hex())); break
            _, q, n = struct.unpack("<3I", b); baris.append("%x %x %x %x" % (a, q, n, p + 12)); p += 12 + (n + 3 & ~3)
z.writestr("isi_mcb1.txt", "\n".join(baris) + "\n")
z.close(); print("paket:", paket, "baris:", len(baris), "aneh:", sum(b[0] == "!" for b in baris))
P
echo "SELESAI: $OUT"; ls -lh "$OUT"
