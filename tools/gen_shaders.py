#!/usr/bin/env python3
"""Kompilasi runtime/shader/* ke SPIR-V: gen_shaders.py [glslang]. Hasil: runtime/shaders.h (ikut disimpan di repo)."""
import struct, subprocess, sys, tempfile
from pathlib import Path

akar = Path(__file__).resolve().parent.parent / "runtime"
glslang = sys.argv[1] if len(sys.argv) > 1 else "glslang"
out = ["// Dibuat oleh tools/gen_shaders.py dari runtime/shader; jangan diedit.", "#pragma once", "#include <stdint.h>"]
for f in ("gx.vert", "gx.frag", "salin.vert", "salin.frag"):
    with tempfile.NamedTemporaryFile(suffix=".spv") as t:
        subprocess.run([glslang, "-V", "--target-env", "vulkan1.1", "-o", t.name, str(akar / "shader" / f)], check=True, stdout=subprocess.DEVNULL)
        b = Path(t.name).read_bytes()
    w = struct.unpack(f"<{len(b) // 4}I", b)
    out.append(f"static const uint32_t k_{f.replace('.', '_')}[] = {{")
    out += ["    " + " ".join(f"0x{x:X}," for x in w[i:i + 12]) for i in range(0, len(w), 12)]
    out.append("};")
(akar / "shaders.h").write_text("\n".join(out) + "\n")
