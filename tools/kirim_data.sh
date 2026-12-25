#!/data/data/com.termux/files/usr/bin/bash
# Ekstrak disc (sekali) dan unggah data uji ke release `data-uji` di repo private. Aman diulang: melanjutkan yang belum.
set -eu
REPO="${REPO:-ifrittrifi/Inazuma-Switch}"
D="/storage/emulated/0/download/1DMP/Compressed/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11]"
ISO="${ISO:-$D/Inazuma Eleven GO Strikers 2013 Xtreme [Xtreme Team - ENG 2.0 by Dani11].iso}"
DISC="${DISC:-/storage/emulated/0/Inazuma-Switch/disc}"
NOD_URL="${NOD_URL:-https://github.com/encounter/nod/releases/download/v2.0.0-alpha.12/nodtool-linux-aarch64}"
NOD_SHA="${NOD_SHA:-33e801c0e4aee7e714ad84e89521f50e2f79005571b9d4779b695e44ea21ff99}"

for c in curl gh tar; do command -v $c >/dev/null || { echo "GAGAL: jalankan dulu: pkg install -y curl gh tar"; exit 1; }; done
gh auth status >/dev/null 2>&1 || { echo "GAGAL: jalankan dulu: gh auth login"; exit 1; }
[ "$(gh repo view "$REPO" --json visibility -q .visibility)" = PRIVATE ] || { echo "GAGAL: $REPO harus private"; exit 1; }

if [ ! -f "$DISC/.lengkap" ]; then
  [ -r "$ISO" ] || { echo "GAGAL: ISO tidak terbaca"; exit 1; }
  rm -rf "$DISC"; mkdir -p "$DISC"
  free=$(df -Pk "$DISC" | awk 'NR==2{print $4}')
  [ "$free" -gt 4400000 ] || { echo "GAGAL: butuh 4,4 GB kosong"; exit 1; }
  echo "[1/2] Ekstrak disc ke $DISC"
  curl -fsSL -o "$HOME/.nod" "$NOD_URL"
  echo "$NOD_SHA  $HOME/.nod" | sha256sum -c - >/dev/null || { echo "GAGAL: unduhan rusak, ulangi"; exit 1; }
  chmod +x "$HOME/.nod"; "$HOME/.nod" extract -q "$ISO" "$DISC"; rm -f "$HOME/.nod"
  touch "$DISC/.lengkap"
fi

echo "[2/2] Unggah ke $REPO"
gh release view data-uji -R "$REPO" >/dev/null 2>&1 || gh release create data-uji -R "$REPO" --title data-uji --notes "Data uji simulasi"
cd "$DISC/files"
kirim() {   # kirim <file>
  n=$(basename "$1"); z=$(stat -c %s "$1")
  ada=$(gh release view data-uji -R "$REPO" --json assets -q ".assets[] | select(.name==\"$n\") | .size")
  [ "$ada" = "$z" ] && { echo "  sudah ada: $n"; return; }
  for i in 1 2 3 4 5; do
    echo "  $n ($((z/1048576)) MB), percobaan $i"
    gh release upload data-uji "$1" -R "$REPO" --clobber && return
    sleep 10
  done
  echo "GAGAL mengunggah $n. Jalankan lagi skrip ini untuk melanjutkan."; exit 1
}
T="$HOME/kecil.tar"
find . -type f ! -path './stream/*' ! \( -size +20000k ! -path './*/*' \) | sort > "$HOME/kecil.txt"
tar cf "$T" --sort=name --mtime=@0 --owner=0 --group=0 -T "$HOME/kecil.txt" 2>/dev/null || tar cf "$T" -T "$HOME/kecil.txt"
kirim "$T"; rm -f "$T" "$HOME/kecil.txt"
for f in *; do [ -f "$f" ] && [ "$(stat -c %s "$f")" -gt 20480000 ] && kirim "$f"; done
echo "SELESAI"
