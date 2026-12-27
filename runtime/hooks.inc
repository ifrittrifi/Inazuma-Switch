// Fungsi SDK yang diganti atau dicatat (lewat -Wl,--wrap). Alamat dari tabel simbol InazumaWii.elf.
#define ASLI(addr) extern "C" void __real_func_##addr(CpuContext *);
// SCGetAspectRatio: 1 = 16:9, 0 = 4:3
SKIP(802D91D0, "SCGetAspectRatio", c->gpr[3] = 1)   // selalu 16:9
TRACE(80287680, "OSInit")
TRACE(8028D930, "__OSInterruptInit")
TRACE(80290340, "__OSThreadInit")
// perpindahan thread (threads.inc)
ASLI(80290BE0)
SKIP(80290BE0, "OSCreateThread", (thread_forget(c->gpr[3]), __real_func_80290BE0(c)))
extern "C" void __wrap_func_80289AE0(CpuContext *c) { thread_save_context(c); }
extern "C" void __wrap_func_80289B60(CpuContext *c) { thread_load_context(c); }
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
    if (fmt == 0x809012A8) {   // errtxt_buff: sys_err_prt baru saja menyusun pesan galat, sesudah ini game berhenti
        host_log("[galat] game berhenti: %s", guest_str(fmt).c_str());
        thread_chain("galat", 0, g_cpu.gpr[1]);
        dvd_terakhir();
#ifndef __SWITCH__
        guest_status();
        usleep(500000); _exit(0);
#endif
        return;
    }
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
// pemutar video (Mobiclip): dekodenya sepenuhnya di CPU. main.cpp menaikkan kecepatan CPU selama video tampil.
extern volatile uint64_t g_videoTampil;
volatile uint64_t g_videoTampil;
ASLI(80345964)
extern "C" void __wrap_func_80345964(CpuContext *c) { g_videoTampil = host_us(); __real_func_80345964(c); }   // Movie_Draw
