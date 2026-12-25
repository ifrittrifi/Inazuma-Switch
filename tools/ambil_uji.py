#!/usr/bin/env python3
"""Siapkan kartu SD tiruan untuk simulasi: ambil_uji.py <sd>. Perlu GH_TOKEN dan GITHUB_REPOSITORY.

Mengambil ELF + system/ dari build terakhir yang berhasil dan data game dari release `data-uji`.
File yang tidak diunggah dibuat kosong (nol) berukuran asli dan dicatat di <sd>/kosong.txt.
"""
import io, json, os, subprocess, sys, zipfile
from pathlib import Path
import urllib.request

repo, tok = os.environ["GITHUB_REPOSITORY"], os.environ["GH_TOKEN"]
api = f"https://api.github.com/repos/{repo}"


def get(url):
    return json.load(urllib.request.urlopen(urllib.request.Request(url, headers={"Authorization": "Bearer " + tok})))


def unduh(url, ke, accept):
    subprocess.run(["curl", "-fsSL", "--retry", "5", "-H", "Authorization: Bearer " + tok, "-H", "Accept: " + accept,
                    "-o", str(ke), url], check=True)


sd = Path(sys.argv[1]); g = sd/"switch/Inazuma-Switch"; g.mkdir(parents=True, exist_ok=True)
perlu = {"Inazuma-Switch", "elf"}
for r in get(f"{api}/actions/runs?status=success&event=workflow_dispatch&per_page=50")["workflow_runs"]:
    if r["name"] not in ("full-build", "no-cache-build"): continue
    art = {a["name"]: a for a in get(r["artifacts_url"])["artifacts"] if not a["expired"]}
    if perlu <= set(art): break
else:
    sys.exit("belum ada build yang berhasil: jalankan full-build dulu")
print("build", r["id"], r["head_sha"][:7])
for n, ke in (("Inazuma-Switch", sd/"switch"), ("elf", sd)):
    unduh(art[n]["archive_download_url"], sd/"a.zip", "application/vnd.github+json")
    zipfile.ZipFile(sd/"a.zip").extractall(ke); (sd/"a.zip").unlink()

files = g/"disc/files"; files.mkdir(parents=True, exist_ok=True)
here = Path(__file__).resolve().parent.parent
subprocess.run(["cp", "-r", str(here/"game/sys"), str(g/"disc/")], check=True)
for a in get(f"{api}/releases/tags/data-uji")["assets"]:
    print("data", a["name"], a["size"], flush=True)
    ke = files/a["name"]; unduh(a["url"], ke, "application/octet-stream")
    if ke.stat().st_size != a["size"]: sys.exit("ukuran salah: " + a["name"])
    if a["name"] == "kecil.tar":
        subprocess.run(["tar", "xf", str(ke), "-C", str(files)], check=True); ke.unlink()
kosong = []
for l in open(here/"game/daftar_file.txt"):
    z, p = l.rstrip("\n").split("\t"); f = g/"disc"/p
    if f.exists():
        if f.stat().st_size != int(z): sys.exit(f"ukuran {p} beda: {f.stat().st_size} / {z}")
        continue
    f.parent.mkdir(parents=True, exist_ok=True)
    with open(f, "wb") as h: h.truncate(int(z))
    kosong.append(p)
(sd/"kosong.txt").write_text("\n".join(kosong))
print("file kosong (tidak diunggah):", len(kosong), kosong[:5])
