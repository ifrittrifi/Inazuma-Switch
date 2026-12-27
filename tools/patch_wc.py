#!/usr/bin/env python3
"""Tambal header WiiCompiled: semua akses memori guest lewat jalur terperiksa.

Kode hasil rekompilasi punya jalur cepat (mis. FlatWriteRam* untuk stack) yang menulis
langsung ke alamat tetap. Runtime kita belum memetakan memori di sana, jadi jalur itu crash.
Pakai: patch_wc.py <dir WiiCompiled>
"""
import re
import sys
from pathlib import Path

inc = Path(sys.argv[1]) / "runtime/include/guest_abi"


def sub(path, pattern, repl, count=1):
    text = path.read_text()
    new, n = re.subn(pattern, repl, text)
    if not n or count and n != count:
        sys.exit(f"patch_wc: {path.name}: '{pattern}' cocok {n} kali, harusnya {count}")
    path.write_text(new)


def by_size(prefix, addr, value=None):
    lines = []
    for size, bits in ((1, 8), (2, 16), (4, 32), (8, 64)):
        call = f"Memory::{prefix}{bits}({addr}" + (f", static_cast<uint{bits}_t>({value}))" if value else ")")
        body = f"{call}; return;" if value else f"return static_cast<T>({call});"
        lines.append(f"    if constexpr (sizeof(T) == {size}) {{ {body} }}")
    return "\n".join(lines) + "\n"


# Semua thread guest berbagi satu CpuContext dan hanya satu yang berjalan pada satu waktu, jadi variabel ini
# tidak perlu per-thread. Di Switch setiap akses thread_local lewat __emutls_get_address (~11% CPU).
sub(inc / "cpu_context.h", r"inline thread_local CpuContext\* g_currentCpuContext", "inline CpuContext* g_currentCpuContext")
sub(inc / "exec_guard.h", r"inline thread_local uint32_t g_currentTranslatedExecutionAddress",
    "inline uint32_t g_currentTranslatedExecutionAddress")
sub(inc / "dispatch.h", r"inline thread_local IndirectResolvedDispatchMemoEntry", "inline IndirectResolvedDispatchMemoEntry")

mem = inc / "memory_access.h"
for name, args, kind, addr in (
    ("FlatLoad", r"uint32_t address", "Read", "address"),
    ("FlatStore", r"uint32_t address, T value", "Write", "address"),
    ("FlatLoadD", r"uint32_t base", "Read", "FlatDispAddress<D>(base)"),
    ("FlatStoreD", r"uint32_t base, T value", "Write", "FlatDispAddress<D>(base)"),
):
    ret = "T" if kind == "Read" else "void"
    body = by_size(kind, addr, "value" if kind == "Write" else None)
    sub(mem, rf"(MKW_MEMORY_FORCE_INLINE {ret} {name}\({args}\) \{{\n)(?:.*\n)*?\}}\n",
        lambda m: m.group(1) + body + "}\n")

# Akses "resolved" (beberapa field lewat satu pointer) dan paired-single meminta pointer host. Dalam mode
# terperiksa aslinya selalu memberi null, sehingga SEMUA akses itu jatuh ke jalur paling lambat. Beri pointer
# dari tabel bias bila seluruh rentang ada di satu potongan RAM; selain itu (MMIO, FIFO GX, tepi wilayah)
# tetap null. Tabel "readable" dipakai juga untuk tulis: penjadwal game diarahkan ke tabel kosong di sana.
sub(mem, r"(?=// Flat form: guest_flat_memory)",
    "MKW_MEMORY_FORCE_INLINE uint8_t* InaHost(uint32_t start, uint32_t length) {\n"
    "    const uintptr_t bias = g_fullReadablePageBias[start >> kPageShift];\n"
    "    if (bias == 0 || g_fullReadablePageBias[(start + length - 1u) >> kPageShift] != bias) [[unlikely]]\n"
    "        return nullptr;\n"
    "    return reinterpret_cast<uint8_t*>((bias - 1u) + start);\n"
    "}\n\n")
sub(mem, r"if \(GuestFlat::RequiresCheckedAccess\(\)\) \{\n(?:\s*//.*\n)*\s*\(void\)needsWrite;\n\s*return nullptr;\n\s*\}",
    "if (GuestFlat::RequiresCheckedAccess()) { (void)needsWrite; return InaHost(guestStart, length); }")
sub(mem, r"if \(GuestFlat::RequiresCheckedAccess\(\) \|\| length == 0 \|\| length > window\) return nullptr;",
    "if (length == 0 || length > window) return nullptr;\n"
    "    if (GuestFlat::RequiresCheckedAccess()) return InaHost(address, length);")
sub(mem, r"if \(GuestFlat::RequiresCheckedAccess\(\) \|\| PsqPairWindowNeedsPolicy<D>\(base\)\) \[\[unlikely\]\]",
    "if (GuestFlat::RequiresCheckedAccess()) return InaHost(address, 8);\n"
    "    if (PsqPairWindowNeedsPolicy<D>(base)) [[unlikely]]")
# salinan cepat lewat alamat flat tetap: alamat itu tidak dipetakan di sini
sub(mem, r"(?=    if \(!g_fullReadablePageBias\[from >> kPageShift\] \|\|)",
    "    if (GuestFlat::RequiresCheckedAccess()) return;\n")
psq = inc.parent / "isa/ppc_isa_quantized.h"
for name, size in (("FlatHost", "Size"), ("ReadableHost", "8"), ("WritableHost", "8")):
    sub(psq, rf"(PpcTryGetPsq{name}Inline\(uint32_t addr\)\n\{{(?:.*\n)*?\s*if \(GuestFlat::RequiresCheckedAccess\(\)\) \[\[unlikely\]\]\n\s*)return nullptr;",
        lambda m: m.group(1) + f"return MemoryInline::InaHost(addr, {size});")

# Katalog fungsi bawaan Mario Kart Wii (alamatnya tidak berlaku untuk game ini)
(inc / "native_cpu_calls.inc").write_text("")

# x86-64 (simulasi) harus berperilaku sama dengan Switch: periksa saat jalan, bukan dilipat.
sub(inc / "flat_memory.h", r"#define MKW_GUEST_FLAT_FIXED_PAGE_SIZE 1\n", "")

# DMA locked cache: register 922 (DMAU) disimpan, menulis 923 (DMAL) menjalankan salinannya (runtime/memory.cpp)
hlp = Path(sys.argv[1]) / "runtime/src/ppc_helpers.cpp"
sub(hlp, r'(?=extern "C" void PPC_WriteSpr\()', 'extern "C" void ina_lc_dma(uint32_t, uint32_t);\n')
sub(hlp, r"(void PPC_WriteSpr\((?:.*\n)*?)(        default:\n)",
    lambda m: m.group(1) + "        case 922: break;\n        case 923: ina_lc_dma(g_sprShadow[922], value); break;\n" + m.group(2))

# Analisis kontrak register antarfungsi: pada fungsi yang saling memanggil hasilnya bisa berganti-ganti tanpa henti
# (terjadi pada kode Inazuma). Sesudah 64 putaran, hasil lama dan baru digabung ke arah yang lebih hati-hati
# (dibaca/mungkin ditulis = gabungan, pasti ditulis = irisan), sehingga pasti berhenti dan tetap benar.
ana = Path(sys.argv[1]) / "translator/src/Translator.Core/Analysis/GuestAbiInterproceduralAnalyzer.cs"
sub(ana, r"        while \(true\)\n        \{\n            var worklistCount = 0;", "        var putaran = 0;\n        while (true)\n        {\n            if (++putaran == 65) Console.WriteLine(\"[translator] kontrak register tidak menetap: digabung\");\n            var worklistCount = 0;")
sub(ana, r"(var next = GuestAbiContractAnalyzer\.Analyze\(Body\(ordinal\), visible\);\n)",
    lambda m: m.group(1) + "                if (putaran > 64) next = Gabung(current[ordinal], next);\n")
sub(ana, r"(?=    private static bool Equivalent\()", '''    private static GuestAbiContract Gabung(GuestAbiContract a, GuestAbiContract b) => b with
    {
        GprReadBeforeWriteMask = a.GprReadBeforeWriteMask | b.GprReadBeforeWriteMask,
        GprPossibleWriteMask = a.GprPossibleWriteMask | b.GprPossibleWriteMask,
        GprReturnMask = a.GprReturnMask | b.GprReturnMask,
        FprReadBeforeWriteMask = a.FprReadBeforeWriteMask | b.FprReadBeforeWriteMask,
        FprPossibleWriteMask = a.FprPossibleWriteMask | b.FprPossibleWriteMask,
        FprReturnMask = a.FprReturnMask | b.FprReturnMask,
        CrReadBeforeWriteMask = (byte)(a.CrReadBeforeWriteMask | b.CrReadBeforeWriteMask),
        CrPossibleWriteMask = (byte)(a.CrPossibleWriteMask | b.CrPossibleWriteMask),
        ReadsXerBeforeWrite = a.ReadsXerBeforeWrite || b.ReadsXerBeforeWrite,
        MayWriteXer = a.MayWriteXer || b.MayWriteXer,
        ReadsCtrBeforeWrite = a.ReadsCtrBeforeWrite || b.ReadsCtrBeforeWrite,
        MayWriteCtr = a.MayWriteCtr || b.MayWriteCtr,
        ReadsLrBeforeWrite = a.ReadsLrBeforeWrite || b.ReadsLrBeforeWrite,
        MayWriteLr = a.MayWriteLr || b.MayWriteLr,
        ReadsFpscrBeforeWrite = a.ReadsFpscrBeforeWrite || b.ReadsFpscrBeforeWrite,
        MayWriteFpscr = a.MayWriteFpscr || b.MayWriteFpscr,
        GqrReadBeforeWriteMask = (byte)(a.GqrReadBeforeWriteMask | b.GqrReadBeforeWriteMask),
        GqrPossibleWriteMask = (byte)(a.GqrPossibleWriteMask | b.GqrPossibleWriteMask),
        HidReadBeforeWriteMask = (byte)(a.HidReadBeforeWriteMask | b.HidReadBeforeWriteMask),
        HidPossibleWriteMask = (byte)(a.HidPossibleWriteMask | b.HidPossibleWriteMask),
        GprDefiniteWriteMask = a.GprDefiniteWriteMask & b.GprDefiniteWriteMask,
        FprDefiniteWriteMask = a.FprDefiniteWriteMask & b.FprDefiniteWriteMask,
        CrDefiniteWriteMask = (byte)(a.CrDefiniteWriteMask & b.CrDefiniteWriteMask),
        DefinitelyWritesXer = a.DefinitelyWritesXer && b.DefinitelyWritesXer,
        DefinitelyWritesCtr = a.DefinitelyWritesCtr && b.DefinitelyWritesCtr,
        DefinitelyWritesLr = a.DefinitelyWritesLr && b.DefinitelyWritesLr,
        DefinitelyWritesFpscr = a.DefinitelyWritesFpscr && b.DefinitelyWritesFpscr,
        GqrDefiniteWriteMask = (byte)(a.GqrDefiniteWriteMask & b.GqrDefiniteWriteMask),
        HidDefiniteWriteMask = (byte)(a.HidDefiniteWriteMask & b.HidDefiniteWriteMask),
        BoundaryFlags = a.BoundaryFlags | b.BoundaryFlags
    };

''')
# Tabel lompatan (switch): di fungsi panjang alamat tabelnya dimuat ke register tetap (r14-r31) jauh sebelum dipakai,
# melewati batas pencarian 192 instruksi (make_user_button, gpiProcessSearch). Sesudah batas itu pencarian diteruskan
# selama register tersebut tidak diisi hal lain, sehingga nilainya tetap pasti.
jt = Path(sys.argv[1]) / "translator/src/Translator.Core/Disassembly/JumpTableDetector.cs"
sub(jt, r"(TryResolveLisAddiConstant\(IReadOnlyList(?:.*\n)*?        for \(var i = startIndex - 1; i >= 0) && startIndex - i <= MaxBacktrackInstructions; i--\)",
    lambda m: m.group(1) + "; i--)")
sub(jt, r"(                value = unchecked\(\(uint\)\(hi \+ low\)\);\n                return true;\n            \}\n)",
    lambda m: m.group(1) + """
            if (startIndex - i > MaxBacktrackInstructions && DefinesGpr(ins, dest.Number))
            {
                break;
            }
""")
def isi(path, nama, badan):
    """Ganti isi fungsi inline `nama` (semua definisinya) dengan `badan`."""
    text, n, at = path.read_text(), 0, 0
    pola = re.compile(rf"\b{nama}\([^;{{}}]*\)\s*(?:noexcept\s*)?\{{")
    while m := pola.search(text, at):
        buka, i = 1, m.end()
        while buka:
            buka += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        text = text[:m.end()] + " " + badan + " }" + text[i:]
        at, n = m.end() + len(badan), n + 1
    if not n:
        sys.exit(f"patch_wc: {nama} tidak ada di {path.name}")
    path.write_text(text)


# Aritmetika pecahan. Aslinya meniru Broadway sampai bit terakhir: isi NaN, pembulatan pengali 25 bit, pembulatan ganda
# fmadds, dan batas FLT_MIN diperiksa di setiap operasi. Di sini cukup operasi host biasa.
flt = inc.parent / "isa/ppc_isa_float.h"
isi(flt, "PpcForce25BitInline", "return value;")
isi(flt, "PpcForceSingleValueInline", "return static_cast<float>(value);")
isi(flt, "PpcAccurateSingleMaddIntermediateInline", "return std::fma(a, c, Subtract ? -b : b);")
isi(flt, "PpcSingleResultNeedsGenericInline", "return result != result;")   # NaN juga penanda "nilai tidak diketahui"
isi(flt, "PpcPairNanLaneBitsInline", "return 0;")
isi(flt, "PpcFlushSingleForNiInline", "return value;")

# Runtime ini selalu memakai jalur terperiksa: jadikan tetapan supaya kompiler membuang cabangnya.
sub(inc / "flat_memory.h", r"extern bool g_requiresCheckedAccess;\ninline bool RequiresCheckedAccess\(\) noexcept \{ return g_requiresCheckedAccess; \}",
    "inline constexpr bool RequiresCheckedAccess() noexcept { return true; }")
isi(mem, "ConvertPpcKnownSingleToSingleBits", "return PpcBitCastToU32Inline(static_cast<float>(value));")

# Penulisan "register + jarak" (hampir semua penulisan ke struktur game). Dalam mode terperiksa aslinya memanggil
# ColdWrite, yaitu fungsi di luar jalur yang menyimpan semua register. Tulis langsung lewat tabel bias saja; alamat
# MMIO dan FIFO GX tidak ada di tabel itu sehingga tetap jatuh ke jalur "Slow".
sub(mem, r"    if \(GuestFlat::RequiresCheckedAccess\(\) \|\| FlatDispMayWriteMmio\(base\)\) \[\[unlikely\]\]\n        return ColdWrite<.*\n", "", 8)
sub(mem, r"(MKW_MEMORY_FORCE_INLINE void FlatWrite\w+\(uint32_t address, \w+ value(?:, float shadow)?\) \{\n(?:    (?:const )?uint\d+_t bits.*\n|    std::memcpy.*\n)*?)    if \(GuestFlat::RequiresCheckedAccess\(\)\) \{ Memory::Write.*\n",
    lambda m: m.group(1), 8)
sub(mem, r"    if \(FlatWriteNeedsPolicy\(address\)\) \[\[unlikely\]\] \{.*\n", "", 8)
# satu tabel bias untuk baca dan tulis; potongan terakhir tiap wilayah kosong, jadi akses yang melewati batas 1 MB aman
sub(mem, r"(TryWriteGuestScalarCoarse\(uint32_t address, T value\) \{\n.*\n)    if \(\(address & kPageMask\).*\n        return false;\n(    const uintptr_t encodedBias = )g_fullWritablePageBias",
    lambda m: m.group(1) + m.group(2) + "g_fullReadablePageBias")
sub(mem, r"(TryGetPointerCoarse\(.*\n    const uintptr_t encodedBias = )g_fullPageBias", lambda m: m.group(1) + "g_fullReadablePageBias")
sub(mem, r"if \(bias == 0 \|\| g_fullReadablePageBias\[\(start \+ length - 1u\) >> kPageShift\] != bias\) \[\[unlikely\]\]", "(void)length;\n    if (bias == 0) [[unlikely]]")
sub(mem, r"(?m)^inline (\w+ Memory::(?:Read|Write)\w+\()", lambda m: "[[gnu::always_inline]] inline " + m.group(1), 12)
sub(psq, r"inline (double Ppc(?:Load|Store)\w*Psq\w*Inline\()", lambda m: "MKW_PPC_FORCE_INLINE " + m.group(1), None)
# tidak ada kode game yang ditulis ulang saat jalan, jadi tidak ada halaman terlindungi
isi(mem if "FlatWriteSpanTouchesExecutable(" in mem.read_text() else inc / "flat_write_policy.h", "FlatWriteSpanTouchesExecutable", "return false;")
# jalur lambat memakai konvensi yang mempertahankan register pemanggil, sehingga fungsi kecil tidak perlu menyimpan apa pun
sub(mem, r"MKW_MEMORY_NO_INLINE (inline void Write(?:Guest|Stack)\w+Outlined\()", lambda m: "MKW_PPC_COLD_PRESERVE " + m.group(1), 6)
sub(mem, r"(?=\[\[gnu::always_inline\]\] inline uint8_t Memory::Read8\()",
    "namespace MemoryInline { template <auto Baca> MKW_PPC_COLD_PRESERVE inline auto ColdRead(uint32_t address) { return Baca(address); } }\n")
sub(mem, r"return MemoryInline::(Read\w+Slow)\(addr\);", lambda m: f"return MemoryInline::ColdRead<MemoryInline::{m.group(1)}>(addr);", 6)
# semua didefinisikan di program yang sama: tidak perlu lewat tabel GOT
sub(mem, r"extern uintptr_t g_fullReadablePageBias\[kPageCount\];", "extern uintptr_t g_fullReadablePageBias[kPageCount] __attribute__((visibility(\"hidden\")));")
sub(inc.parent / "isa/ppc_isa_config.h", r"(#define MKW_PPC_COLD_PRESERVE MKW_PPC_NO_INLINE MKW_PPC_COLD)\n(#define MKW_PPC_COLD_LEAF MKW_PPC_NO_INLINE MKW_PPC_COLD)\n",
    lambda m: m.group(1) + " __attribute__((preserve_most))\n" + m.group(2) + "\n")
# bila tabel bias kosong, tidak ada tabel lain yang perlu dicoba: langsung ke memory.cpp (FIFO GX lewat sini)
isi(mem, "WriteGuestScalarOutlined", "WriteScalarSlow(address, value);")
isi(mem, "WriteGuestFloat32Outlined", "WriteFloat32Slow(address, value);")
isi(mem, "WriteGuestFloat64Outlined", "WriteFloat64Slow(address, value);")
print("patch_wc: ok")
