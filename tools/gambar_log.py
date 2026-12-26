#!/usr/bin/env python3
"""PPM hasil simulasi menjadi JPEG kecil (base64) di log: gambar_log.py <lebar> <berkas...>"""
import base64, io, os, sys
from PIL import Image
for p in sys.argv[2:]:
    try: im = Image.open(p).convert("RGB")
    except Exception as e: print("=== GAMBAR-GAGAL", p, e); continue
    w = int(sys.argv[1]); im = im.resize((w, im.height * w // im.width), Image.LANCZOS)
    b = io.BytesIO(); im.save(b, "JPEG", quality=80)
    print("=== GAMBAR", os.path.basename(p)); t = base64.b64encode(b.getvalue()).decode()
    for i in range(0, len(t), 3000): print("G:" + t[i:i+3000])
    print("=== AKHIR-GAMBAR")
