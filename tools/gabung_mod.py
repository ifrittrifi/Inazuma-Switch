#!/usr/bin/env python3
"""Gabungkan kode mod Xtreme ke main.dol sebelum diterjemahkan.

  gabung_mod.py <game> <main_gabung.dol> <functions.map>

<game> berisi sys/main.dol, files/Code/CustomCode.bin dan files/InazumaWii.elf (dari disc sendiri).
Di Wii, loader Kamek di main.dol membaca CustomCode.bin saat boot, menaruhnya di heap, lalu menambal kode
game. Kode hasil rekompilasi tidak bisa ditambal saat jalan, jadi langkah yang sama dilakukan di sini pada
alamat tetap BASE (sesudah stack, sebelum arena MEM1); runtime/alamat.h (kArenaLo) menaikkan awal arena.
Nama dan awal fungsi dari tabel simbol InazumaWii.elf.
"""
import struct, sys
from pathlib import Path

DOL_SHA1 = "43d2f8a609f8a224dff069e8397c4d2fcc333857"
BASE = 0x809D7DC0            # OSInit 0x802877C4: awal arena retail (__ArenaLo dibulatkan ke 32)
HOOK = 0x803313D0            # bl ke loader; aslinya li r3,1
LOADER = (0x804EACD0, 0x804EC500)
TEXT = (0x80020B00, 0x80480068)
INIT = (0x80004000, 0x8000671C)
u32 = lambda b, o: struct.unpack_from(">I", b, o)[0]


class Dol:
    def __init__(self, data):
        self.b = bytearray(data)
        self.s = [(u32(data, i*4), u32(data, 0x48+i*4), u32(data, 0x90+i*4)) for i in range(18)]

    def at(self, a):
        for o, v, z in self.s:
            if z and v <= a < v + z:
                return o + a - v
        sys.exit(f"alamat {a:08X} di luar main.dol")

    def rd(self, a): return u32(self.b, self.at(a))

    def tambah(self, addr, data, kode):
        i = next(i for i in (range(7) if kode else range(7, 18)) if not self.s[i][2])
        while len(self.b) % 32: self.b.append(0)
        off = len(self.b); self.b += data
        for base, v in ((0, off), (0x48, addr), (0x90, len(data))): struct.pack_into(">I", self.b, base+i*4, v)
        self.s[i] = (off, addr, len(data))


def branch(w, a):
    """Tujuan b/bl/bc langsung, atau None."""
    op = w >> 26
    if op == 18: x = w & 0x3FFFFFC; x -= (x & 0x2000000) << 1
    elif op == 16: x = w & 0xFFFC; x -= (x & 0x8000) << 1
    else: return None
    return (x if w & 2 else a + x) & 0xFFFFFFFF


def elf_functions(e):
    shoff, n = u32(e, 32), struct.unpack_from(">H", e, 48)[0]
    sh = [struct.unpack_from(">10I", e, shoff + i*40) for i in range(n)]
    tab = next(s for s in sh if s[1] == 2)
    stro = next(s[4] for i, s in enumerate(sh) if s[1] == 3 and i == tab[6])
    f = {}
    for o in range(tab[4], tab[4] + tab[5], 16):
        nm, v, z, info = struct.unpack_from(">IIIB", e, o)
        if info & 15 == 2: f[v] = (z, e[stro+nm:e.index(b"\0", stro+nm)].decode("latin1"))
    return f


def main(game, out_dol, out_map):
    import hashlib
    game = Path(game)
    raw = (game/"sys/main.dol").read_bytes()
    if hashlib.sha1(raw).hexdigest() != DOL_SHA1: sys.exit("main.dol bukan versi yang diperiksa")
    dol = Dol(raw)
    k = (game/"files/Code/CustomCode.bin").read_bytes()
    funcs = elf_functions((game/"files/InazumaWii.elf").read_bytes())
    if k[:6] != b"Kamek\0" or struct.unpack_from(">H", k, 6)[0] != 2: sys.exit("CustomCode.bin bukan Kamek v2")
    bss, size, c0, c1 = struct.unpack_from(">4I", k, 8)
    if c0 != c1: sys.exit("mod punya constructor: belum ditangani")
    img = bytearray(k[32:32+size]) + bytes(bss)
    end = BASE + len(img)

    def put(a, fmt, v):
        buf, o = (img, a - BASE) if BASE <= a < end else (dol.b, dol.at(a))
        struct.pack_into(fmt, buf, o, v)
    def get(a): return u32(img, a - BASE) if BASE <= a < end else dol.rd(a)
    res = lambda v: v if v & 0x80000000 else BASE + v

    entries, p, count = {}, 32 + size, 0
    while p < len(k):
        w = u32(k, p); p += 4; cmd, a = w >> 24, w & 0xFFFFFF
        if a == 0xFFFFFE: a = u32(k, p); p += 4
        else: a += BASE
        v = u32(k, p); p += 4; t = res(v); count += 1
        if cmd == 1: put(a, ">I", t)
        elif cmd == 4: put(a, ">H", t & 0xFFFF)
        elif cmd == 5: put(a, ">H", t >> 16)
        elif cmd == 6: put(a, ">H", ((t >> 16) + (t >> 15 & 1)) & 0xFFFF)
        elif cmd in (10, 64, 65):
            old = {10: get(a) & 0xFC000003, 64: 0x48000000, 65: 0x48000001}[cmd]
            put(a, ">I", old | (t - a) & 0x3FFFFFC)
            if BASE <= t < end: entries.setdefault(t, "xt_%x" % (t - BASE))
        elif cmd == 32: put(a, ">I", v)
        elif cmd == 33: put(a, ">H", v & 0xFFFF)
        elif cmd == 34: put(a, ">B", v & 0xFF)
        else: sys.exit(f"perintah Kamek {cmd} belum ditangani")

    # shdEffInit (thread pemuat) menandai sistem efek siap (stw r30,252(r3)) sebelum EffectSystem::Initialize
    # membuat daftarnya; effDraw di thread utama lalu membaca daftar kosong. Tandai sesudah selesai.
    for a, lama, baru in ((0x8033D218, 0x93C300FC, 0x60000000), (0x8033D23C, 0x832300FC, 0x7FD9F378),
                          (0x8033D258, 0x48000014, 0x60000000), (0x8033D25C, 0x3C630001, 0x3C608090),
                          (0x8033D260, 0x38000000, 0x386323A8), (0x8033D264, 0x9003C014, 0x93C300FC),
                          (0x8033D268, 0x9003C018, 0x60000000)):
        if get(a) != lama: sys.exit(f"{a:08x}: {get(a):08x}, bukan {lama:08x}")
        put(a, ">I", baru)

    # Sisa tugas loader: ID game di 0x80000004 menjadi 'XT', lalu instruksi asli (li r3,1).
    while len(img) % 32: img += b"\0"
    stub = BASE + len(img)
    img += struct.pack(">8I", 0x3C808000, 0x38605854, 0xB0640004, 0x38600001, 0x4E800020, 0, 0, 0)
    entries[stub] = "xt_loader_done"
    put(HOOK, ">I", 0x48000001 | (stub - HOOK) & 0x3FFFFFC)
    # Kode dan data dipisah: penerjemah menganggap alamat yang dirujuk di bagian kode sebagai fungsi.
    dol.tambah(BASE, bytes(img[:c0]), True)
    dol.tambah(BASE + c0, bytes(img[c0:stub-BASE]), False)
    dol.tambah(stub, bytes(img[stub-BASE:]), True)

    # Pointer fungsi di dalam mod (tabel callback): sesudah blr/b tanpa link, dan awalnya instruksi.
    code_end = BASE + size
    for o in range(0, size, 4):
        v = u32(img, o)
        if BASE < v < code_end and not v & 3 and v not in entries and u32(img, v-BASE-4) in (0x4E800020, 0) \
           and u32(img, v-BASE) >> 16 == 0x9421: entries[v] = "xt_%x" % (v-BASE)

    # Lompatan dari game ke luar fungsinya sendiri: gua kode ENG di .rodata, dan titik kembali di tengah fungsi.
    starts = {a: n for a, (z, n) in funcs.items()}
    owner = sorted((a, a + z) for a, (z, n) in funcs.items())
    import bisect
    keys = [a for a, _ in owner]
    def inside(t):
        i = bisect.bisect_right(keys, t) - 1
        return i >= 0 and owner[i][0] <= t < owner[i][1]
    elf = (game/"files/InazumaWii.elf").read_bytes()
    resume, caves, todo, seen = {}, {}, list(entries), set()
    for a in range(TEXT[0], TEXT[1], 4):
        t = branch(dol.rd(a), a) if dol.rd(a) >> 26 == 18 else None
        if t is None or t < 0x80000000 or TEXT[0] <= t < TEXT[1] or INIT[0] <= t < INIT[1] or BASE <= t < stub + 32: continue
        caves[t] = "eng_%x" % t; todo.append(t)
    # telusuri kode mod dan gua kode
    def ok(a): return BASE <= a < code_end or stub <= a < stub + 20 or (0x80480180 <= a < 0x804C67E0)
    text_end = BASE + c0     # sesudah .ctors hanya data
    while True:
        if not todo:
            # Fungsi yang hanya dipanggil lewat pointer: kode sesudah blr yang belum tercapai.
            a = next((x for x in range(BASE, text_end, 4) if x not in seen and (x == BASE or dol.rd(x-4) == 0x4E800020)
                      and dol.rd(x) >> 26 not in (0, 63)), None)
            if a is None:
                # cabang switch: kode sesudah bctr atau b, dicapai lewat tabel lompat (bukan awal fungsi)
                a = next((x for x in range(BASE, text_end, 4) if x not in seen and x > BASE and (dol.rd(x-4) == 0x4E800420 or dol.rd(x-4) & 0xFC000001 == 0x48000000)
                          and dol.rd(x) >> 26 not in (0, 63)), None)
                if a is None: break
                todo.append(a); continue
            entries.setdefault(a, "xt_%x" % (a-BASE)); todo.append(a)
        a = todo.pop()
        while ok(a) and a not in seen:
            seen.add(a); w = dol.rd(a); t = branch(w, a)
            if t is not None:
                if ok(t):
                    todo.append(t)
                    if w & 1: entries.setdefault(t, "xt_%x" % (t-BASE)) if BASE <= t else caves.setdefault(t, "eng_%x" % t)
                elif t in starts: pass
                elif inside(t): resume[t] = "lanjut_%x" % t
                else: sys.exit(f"lompatan {a:08X} -> {t:08X} tidak dikenal")
                if w >> 26 == 18 and not w & 1: break
            elif w == 0x4E800020 or w == 0x4E800420: break
            a += 4
    # Tujuan bl yang bukan awal simbol (pintu masuk _savegpr_NN dan kawan-kawan) juga awal fungsi.
    masuk = {}
    for lo, hi in (INIT, TEXT):
        for a in range(lo, hi & ~3, 4):
            w = dol.rd(a)
            if w >> 26 == 18 and w & 1:
                t = branch(w, a)
                if INIT[0] <= t < INIT[1] or TEXT[0] <= t < TEXT[1]: masuk[t] = "masuk_%x" % t
    all_ = {**masuk, **starts, **resume, **caves, **entries}
    Path(out_dol).write_bytes(dol.b)
    Path(out_map).write_text("".join(f"{a:08x} {n}\n" for a, n in sorted(all_.items())))
    arena = stub + 32
    import re
    alamat = (Path(__file__).resolve().parent.parent/"runtime/alamat.h").read_text()
    if int(re.search(r"kArenaLo = (0x[0-9A-F]+)", alamat)[1], 16) != arena: sys.exit(f"kArenaLo di alamat.h harus 0x{arena:08X}")
    print(f"mod: {count} perintah, kode {size:#x} + bss {bss:#x} di {BASE:08X}; awal arena MEM1 {arena:08X}")
    print(f"fungsi: {len(starts)} dari ELF, {len(entries)} mod, {len(caves)} gua ENG, {len(resume)} titik lanjut")
    dead = [a for a in range(BASE, text_end, 4) if a not in seen]
    print(f"mod: {len(dead)} dari {c0 // 4} kata .text tidak tercapai (tabel lompat/konstanta)")
    return dol, entries, caves, resume, seen


if __name__ == "__main__":
    if len(sys.argv) != 4: sys.exit(__doc__)
    main(*sys.argv[1:])
