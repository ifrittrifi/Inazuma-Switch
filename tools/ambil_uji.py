#!/usr/bin/env python3
"""Ambil ELF + system/ dari build terakhir yang berhasil: ambil_uji.py <sd>. Perlu GH_TOKEN dan GITHUB_REPOSITORY."""
import json, os, subprocess, sys, zipfile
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
