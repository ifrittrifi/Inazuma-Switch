// Hanya simulasi: jurus dilewati karena paket datanya tidak ada di data uji. Disertakan dari guest.cpp.
volatile bool g_tanpaJurus;
ASLI(8009C4F0)
extern "C" void __wrap_func_8009C4F0(CpuContext *c) { if (!g_tanpaJurus) __real_func_8009C4F0(c); }   // waza_start_check
// berkas pengganti kadang bukan tekstur: anggap kosong (game asli berhenti dengan "tex type err")
ASLI(80336A90)
extern "C" void __wrap_func_80336A90(CpuContext *c) {   // shdTexOpen(data, nomor)
    if (c->gpr[3] && MemoryInline::Read32Slow(c->gpr[3]) != 0x53485458) { host_log("[uji] tekstur %d kosong", int(c->gpr[4])); c->gpr[3] = 0; }
    __real_func_80336A90(c);
}
// kelancaran video, tiap detik: berapa gambar didekode dan ditampilkan, berapa kali pemutar menyisipkan suara hening
static uint32_t g_vDekode, g_vTampil, g_vGambar, g_vHilang, g_vHening, g_vSuara, g_vPanjang;
ASLI(8036E160)
extern "C" void __wrap_func_8036E160(CpuContext *c) { __real_func_8036E160(c); g_vDekode++; }   // MOGetYUVImage
ASLI(80346584)
extern "C" void __wrap_func_80346584(CpuContext *c) { __real_func_80346584(c); g_vHening++; }   // MoDemo_GetSilenceFrame
ASLI(80346218)
extern "C" void __wrap_func_80346218(CpuContext *c) { __real_func_80346218(c); g_vSuara++; g_vPanjang += g_aiPanjang / 4; }   // Movie_AudioCallback
ASLI(80345964)
extern "C" void __wrap_func_80345964(CpuContext *c) {   // Movie_Draw
    static uint64_t t;
    static uint32_t a[7];
    const uint64_t kini = host_us();
    if (g_vDekode != g_vTampil) { g_vHilang += g_vDekode - g_vTampil - 1; g_vTampil = g_vDekode; }
    g_vGambar++;
    const uint32_t b[7] = {g_vDekode, g_vHilang, g_vGambar, g_vSuara, g_vHening, g_vPanjang, uint32_t(g_retrace)};
    if (kini - t >= 1000000) {
        host_log("[video] %4llu ms: dekode=%u hilang=%u draw=%u penampung=%u hening=%u sampel=%u retrace=%u cadangan=%d frek=%u fps256=%u", (unsigned long long)((kini - t) / 1000),
                 b[0] - a[0], b[1] - a[1], b[2] - a[2], b[3] - a[3], b[4] - a[4], b[5] - a[5], b[6] - a[6], host_audio_level(),
                 MemoryInline::Read32Slow(0x8050E524), MemoryInline::Read32Slow(0x8050E530));
        t = kini; memcpy(a, b, sizeof a);
    }
    __real_func_80345964(c);
}
