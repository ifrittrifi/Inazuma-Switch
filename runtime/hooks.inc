// Fungsi SDK yang diganti atau dicatat (lewat -Wl,--wrap). Alamat dari tabel simbol InazumaWii.elf.
#define ASLI(addr) extern "C" void __real_func_##addr(CpuContext *);
// SCGetAspectRatio: 1 = 16:9, 0 = 4:3
SKIP(802D91D0, "SCGetAspectRatio", c->gpr[3] = config().lebar ? 1 : 0)
TRACE(80287680, "OSInit")
TRACE(8028D930, "__OSInterruptInit")
TRACE(80290340, "__OSThreadInit")
// perpindahan thread (threads.inc)
ASLI(80290BE0)
SKIP(80290BE0, "OSCreateThread", (thread_forget(c->gpr[3]), __real_func_80290BE0(c)))
extern "C" void __wrap_func_80289AE0(CpuContext *c) { thread_save_context(c); }
extern "C" void __wrap_func_80289B60(CpuContext *c) { thread_load_context(c); }
// jam konsol: di Wii time base berisi waktu setempat sejak 1-1-2000 (tanggal save, jadwal latihan)
static uint64_t waktu_wii() {
    static const uint64_t awal = [] {
        const time_t kini = time(nullptr);
        struct tm t {};
        if (kini <= 0 || !localtime_r(&kini, &t)) return uint64_t(0);
        int y = t.tm_year + 1900, m = t.tm_mon + 1;
        if (m <= 2) --y, m += 12;
        const int64_t hari = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + t.tm_mday - 1 - 730425;
        const int64_t detik = hari * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
        return (detik > 0 ? uint64_t(detik) * 60750000u : 0) - PPC_ReadTimeBase();
    }();
    return awal + PPC_ReadTimeBase();
}
extern "C" void __wrap_func_802919C0(CpuContext *c) { const uint64_t t = waktu_wii(); c->gpr[3] = t >> 32; c->gpr[4] = uint32_t(t); }   // OSGetTime
extern "C" void __wrap_func_802919E0(CpuContext *c) { c->gpr[3] = uint32_t(waktu_wii()); }                                          // OSGetTick
// disc
ASLI(80295C30)
SKIP(80295C30, "DVDOpen", (host_log("[dvd] open \"%s\"", guest_str(c->gpr[3]).c_str()), __real_func_80295C30(c)))
SKIP(80295EA0, "DVDReadAsyncPrio", dvd_read_async(c))
SKIP(80295F90, "DVDReadPrio", c->gpr[3] = dvd_read(c->gpr[3], c->gpr[4], c->gpr[5], c->gpr[6]))
SKIP(8029A3D0, "DVDGetDriveStatus", c->gpr[3] = 0)
SKIP(8029A840, "DVDCancel", c->gpr[3] = 0)
SKIP(8029A4D0, "DVDCancelAsync", (ios_reply(c, c->gpr[4], 0, c->gpr[3]), c->gpr[3] = 1))
// grafis
TRACE(802AA270, "GXInit")
ASLI(802ADF40)
SKIP(802ADF40, "GXCopyDisp", (__real_func_802ADF40(c), gx_flush()))
SKIP(802ACD40, "GXDrawDone", gx_draw_done())
// DMA locked cache (dipakai NW4R menyusun matriks): r3 = tujuan, r4 = asal, r5 = blok 32 byte (0 = 128)
static void lc_dma(CpuContext *c, const char *arah) {
    const uint32_t n = (c->gpr[5] ? c->gpr[5] & 127 : 128) * 32;
    uint8_t *ke = const_cast<uint8_t *>(guest_ptr(c->gpr[3], n));
    const uint8_t *dari = guest_ptr(c->gpr[4], n);
    if (ke && dari) std::memcpy(ke, dari, n);
    else host_log("[lc] %s 0x%08X <- 0x%08X (%u) di luar memori", arah, c->gpr[3], c->gpr[4], n);
}
extern "C" void __wrap_func_802894C0(CpuContext *c) { lc_dma(c, "simpan"); }
extern "C" void __wrap_func_80289490(CpuContext *c) { lc_dma(c, "muat"); }
extern "C" void __wrap_func_802895A0(CpuContext *) {}   // LCQueueWait: DMA selalu sudah selesai
// suara: chip DSP tidak ada, pencampurannya di ax.inc
SKIP(80288F00, "__OSInitAudioSystem", (void)0)
SKIP(802A4EB0, "__AI_SRC_INIT", (void)0)
SKIP(802A6D60, "__AXOutInitDSP", (void)0)
extern "C" void __wrap_func_802A4B20(CpuContext *c) { g_aiAlamat = c->gpr[3] & 0x3FFFFFFF; g_aiPanjang = c->gpr[4]; }   // AIInitDMA
// IOS
SKIP(802D1E00, "IOS_Open", c->gpr[3] = ios_open_path(c->gpr[3]))
SKIP(802D1CE0, "IOS_OpenAsync", ios_open_async(c))
SKIP(802D1FF0, "IOS_Close", ios_close(c, false))
SKIP(802D1F30, "IOS_CloseAsync", ios_close(c, true))
SKIP(802D26E0, "IOS_Ioctl", ios_ioctl(c))
SKIP(802D25A0, "IOS_IoctlAsync", ios_ioctl_async(c))
SKIP(802D2A40, "IOS_Ioctlv", ios_ioctlv(c))
SKIP(802D2950, "IOS_IoctlvAsync", ios_ioctlv_async(c))
SKIP(802D20A0, "IOS_ReadAsync", ios_rw(c, true, false))
SKIP(802D21A0, "IOS_Read", ios_rw(c, false, false))
SKIP(802D22B0, "IOS_WriteAsync", ios_rw(c, true, true))
SKIP(802D23B0, "IOS_Write", ios_rw(c, false, true))
SKIP(802D24C0, "IOS_SeekAsync", ios_seek_async(c))
// Wii Remote: Bluetooth tidak ada, Classic Controller selalu terpasang di kanal 1 (pad.inc)
SKIP(802F03C0, "WUDInit", c->gpr[3] = 0)
SKIP(802DD8C0, "WPADGetStatus", c->gpr[3] = 3)   // WPAD_STATE_SETUP
SKIP(802DEFD0, "WPADProbe", wpad_probe(c))
SKIP(80325350, "KPADRead", kpad_read(c))
SKIP(802DF350, "WPADGetInfoAsync", c->gpr[3] = uint32_t(-1))
SKIP(802DF680, "WPADIsMotorEnabled", c->gpr[3] = 0)
SKIP(802DF570, "WPADControlMotor", (void)0)
// kontroler GameCube
SKIP(802A3CD0, "PADInit", c->gpr[3] = 1)
SKIP(802A3E30, "PADRead", ([](CpuContext *x) {
    for (uint32_t i = 0; i < 48; i += 4) MemoryInline::Write32Slow(x->gpr[3] + i, i % 12 == 8 ? 0x0000FF00u : 0);   // err = -1
    x->gpr[3] = 0;
}(c)))
// pergantian adegan: r3/r4 = nomor adegan (2 = menu, 3 = pertandingan)
#ifndef __SWITCH__
void sim_adegan(uint32_t &h, uint32_t &l);   // sim/host.cpp: skrip uji boleh membelokkan
#endif
ASLI(800313B4)
extern "C" void __wrap_func_800313B4(CpuContext *c) {
#ifndef __SWITCH__
    sim_adegan(c->gpr[3], c->gpr[4]);
#endif
    host_log("[adegan] %d/%d", (int)c->gpr[3], (int)c->gpr[4]);
    __real_func_800313B4(c);
}
// pesan game: OSReport dicatat sekali tiap jenis (di Wii eceran tidak tampil di mana pun)
static void pesan_game(const char *jenis, uint32_t fmt, uint32_t lr) {
    static uint32_t sudah[60], n;
    for (uint32_t i = 0; i < n; i++)
        if (sudah[i] == fmt) return;
    if (n >= 60) return;
    sudah[n++] = fmt;
    std::string teks = guest_str(fmt);
    for (char &ch : teks)
        if (ch == '\n' || ch == '\r') ch = ' ';
    host_log("[game] %s lr=0x%08X: %s", jenis, lr, teks.c_str());
}
SKIP(8028A0D0, "OSReport", pesan_game("OSReport", c->gpr[3], c->lr))
SKIP(8028A150, "OSVReport", pesan_game("OSVReport", c->gpr[3], c->lr))
// LACAK
#include <map>
static std::string rantai(uint32_t sp) {
    std::string s; char b[16];
    for (int i = 0; i < 9; i++) {
        const uint8_t *p = guest_ptr(sp, 4); if (!p) break;
        const uint32_t up = be32_at(p); const uint8_t *q = up > sp ? guest_ptr(up + 4, 4) : nullptr; if (!q) break;
        snprintf(b, sizeof b, " %08X", be32_at(q)); s += b; sp = up;
    }
    return s;
}
struct Riwayat { uint32_t n; std::string ambil, bebas; };
static std::map<uint32_t, Riwayat> g_riwayat;
ASLI(802CF2B0)
extern "C" void __wrap_func_802CF2B0(CpuContext *c) {
    auto it = g_riwayat.find(c->gpr[4]);
    if (it != g_riwayat.end()) { if (!it->second.bebas.empty()) host_log("[bebas] DUA KALI %08X dulu%s kini%s", c->gpr[4], it->second.bebas.c_str(), rantai(c->gpr[1]).c_str()); it->second.bebas = rantai(c->gpr[1]); }
    else if (c->gpr[4]) host_log("[bebas] ASING %08X%s", c->gpr[4], rantai(c->gpr[1]).c_str());
    __real_func_802CF2B0(c);
}
ASLI(802CF200)
extern "C" void __wrap_func_802CF200(CpuContext *c) {
    const uint32_t n = c->gpr[4], sp = c->gpr[1];
    __real_func_802CF200(c);
    if (c->gpr[3]) g_riwayat[c->gpr[3]] = {n, rantai(sp), ""};
}
ASLI(801B0220)
extern "C" void __wrap_func_801B0220(CpuContext *c) {
    const uint32_t o = c->gpr[3];
    auto it = g_riwayat.upper_bound(o);
    if (it != g_riwayat.begin()) { --it; host_log("[ssa] rel %08X spp=%08X di blok %08X+%X (%X)", o, MemoryInline::Read32Slow(o + 28), it->first, o - it->first, it->second.n);
        host_log("[ssa]   ambil%s", it->second.ambil.c_str()); if (!it->second.bebas.empty()) host_log("[ssa]   SUDAH BEBAS%s", it->second.bebas.c_str()); }
    host_log("[ssa]   dipanggil%s", rantai(c->gpr[1]).c_str());
    __real_func_801B0220(c);
}
