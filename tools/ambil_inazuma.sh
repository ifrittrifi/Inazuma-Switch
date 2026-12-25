#!/data/data/com.termux/files/usr/bin/bash
# Ambil kode game Inazuma dari ISO -> 1 zip (ISO tidak diubah)
set -eu
D="/storage/emulated/0/download/1DMP/Compressed/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11]"
ISO="${1:-$D/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11].iso}"
OUT="${OUT:-/storage/emulated/0/Download/inazuma_port.zip}"
NOD_URL="${NOD_URL:-https://github.com/encounter/nod/releases/download/v2.0.0-alpha.12/nodtool-linux-aarch64}"
NOD_SHA="${NOD_SHA:-33e801c0e4aee7e714ad84e89521f50e2f79005571b9d4779b695e44ea21ff99}"
W="$HOME/inazuma_kerja"

[ -r "$ISO" ] || { echo "GAGAL: ISO tidak terbaca. Jalankan termux-setup-storage, lalu cek nama file."; exit 1; }
for c in curl zip sha256sum; do command -v $c >/dev/null || { echo "GAGAL: jalankan dulu: pkg install -y curl zip coreutils"; exit 1; }; done
rm -rf "$W"; rm -f "$OUT"; mkdir -p "$W/x" "$W/p"
need=$(( $(stat -c %s "$ISO") / 1024 + 200000 ))
free=$(df -Pk "$W" | awk 'NR==2{print $4}')
[ "$free" -gt "$need" ] || { echo "GAGAL: butuh $((need/1024)) MB kosong, sisa $((free/1024)) MB"; exit 1; }

echo "[1/3] Unduh nodtool"
curl -fL -o "$W/nod" "$NOD_URL"
echo "$NOD_SHA  $W/nod" | sha256sum -c - >/dev/null || { echo "GAGAL: unduhan rusak, ulangi"; exit 1; }
chmod +x "$W/nod"
echo "[2/3] Ekstrak ISO (beberapa menit)"
"$W/nod" info "$ISO" > "$W/p/info.txt" 2>&1 || true
"$W/nod" extract -q "$ISO" "$W/x"
[ -f "$W/x/sys/main.dol" ] || { echo "GAGAL: main.dol tidak ada"; exit 1; }
echo "[3/3] Buat zip"
cp -r "$W/x/sys" "$W/p/sys"
[ -f "$W/x/tmd.bin" ] && cp "$W/x/tmd.bin" "$W/p/"
cd "$W/x"
find files -type f -printf '%s\t%p\n' | sort -k2 > "$W/p/daftar_file.txt"
find files -type f \( -ipath 'files/Code/*' -o -iname '*.rel' -o -iname '*.dol' -o -iname '*.rso' -o -iname '*.sel' -o -iname '*.elf' -o -iname '*.map' \) | while IFS= read -r f; do
  mkdir -p "$W/p/$(dirname "$f")"; cp "$f" "$W/p/$f"
done
cd "$W/p"; find . -type f -exec sha256sum {} + > "$W/sha.txt"; mv "$W/sha.txt" sha256.txt
zip -qr "$OUT" .
cd "$HOME"; rm -rf "$W"
echo "SELESAI: $OUT"; ls -lh "$OUT"
