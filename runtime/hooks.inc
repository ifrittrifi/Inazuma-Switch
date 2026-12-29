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
SKIP(80295F90, "DVDReadPrio", c->gpr[3] = dvd_read_tidur(c, c->gpr[3], c->gpr[4], c->gpr[5], c->gpr[6]))
SKIP(8029A3D0, "DVDGetDriveStatus", c->gpr[3] = 0)
SKIP(8029A840, "DVDCancel", c->gpr[3] = 0)
SKIP(8029A4D0, "DVDCancelAsync", (ios_reply(c, c->gpr[4], 0, c->gpr[3]), c->gpr[3] = 1))
// grafis
TRACE(802AA270, "GXInit")
ASLI(802ADF40)
SKIP(802ADF40, "GXCopyDisp", (__real_func_802ADF40(c), gx_flush()))
SKIP(802ACD40, "GXDrawDone", gambar_selesai(c))
SKIP(8032E16C, "wiiVintWait", tunggu_layar(c))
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
SKIP(80286A30, "PPCHalt", (host_log("[galat] PPCHalt"), host_guest_halt()))

// Gambar nama jurus versi final dikompres tanpa kepala FC AA 55 A7 (+4 ukuran jadi). shdUnpack menerimanya, tetapi
// shdUnpackGetSize menghentikan game; ukurannya dihitung dari aliran datanya. 0 = bukan data terkompresi.
static uint32_t ukuran_tanpa_kepala(uint32_t p) {
    uint32_t n = 0;
    const uint32_t batas = p + 0x400000;
    auto baca = [&]() -> uint32_t { const uint8_t *q = p < batas ? guest_ptr(p, 1) : nullptr; p++; return q ? *q : 0x100u; };
    while (n <= 0x2000000) {
        const uint32_t k = baca();
        if (k == 0) return n;
        if (k > 0xFF) return 0;
        uint32_t panjang, x = 0;
        if (k & 0x80) {                       // salin dari hasil: jarak 13 bit, lalu sambungan 011nnnnn
            x = baca();
            const uint32_t jarak = (k & 0x1F) << 8 | x;
            if (x > 0xFF || jarak == 0 || jarak > n) return 0;
            n += (k >> 5 & 3) + 4;
            for (const uint8_t *q; (q = guest_ptr(p, 1)) && (*q & 0xE0) == 0x60; p++) n += *q & 0x1F;
        } else if (k & 0x40) {                // ulang satu byte
            panjang = k & 0x0F;
            if (k & 0x10) panjang = panjang << 8 | (x = baca());
            if (x > 0xFF || baca() > 0xFF) return 0;
            n += panjang + 4;
        } else {                              // salin apa adanya
            panjang = k & 0x1F;
            if (k & 0x20) panjang = panjang << 8 | (x = baca());
            if (x > 0xFF) return 0;
            n += panjang; p += panjang;
        }
    }
    return 0;
}
// Bila tetap salah, catat berkas jurus yang sedang dipegang (g_pWaza + 6052: 7 cFile, +4 alamat, +8 ukuran) dan paketnya.
ASLI(80333BB4)
extern "C" void __wrap_func_80333BB4(CpuContext *c) {
    const uint32_t a = c->gpr[3];
    auto kata = [](uint32_t p) { return guest_ptr(p, 4) ? MemoryInline::Read32Slow(p) : 0u; };
    auto balik = [&](uint32_t p) { return __builtin_bswap32(kata(p)); };
    if (kata(a) != 0xFCAA55A7u) {
        if (const uint32_t n = ukuran_tanpa_kepala(a)) { c->gpr[3] = n; return; }
        host_log("[galat] kepala salah di 0x%08X: %08X %08X %08X %08X lr=0x%08X", a, kata(a), kata(a + 4), kata(a + 8), kata(a + 12), c->lr);
        const uint32_t waza = kata(0x8050D820u);
        for (uint32_t i = 0; waza && i < 7; i++)
            if (const uint32_t f = kata(waza + 6052 + i * 4))
                host_log("[galat] cFile %u: alamat=0x%08X ukuran=0x%X isi=%08X %08X", i, kata(f + 4), kata(f + 8), kata(kata(f + 4)), kata(kata(f + 4) + 4));
        host_log("[galat] muat terakhir: arsip=%u ofs=0x%X ukuran=0x%X ke=0x%08X mcb=0x%X id=0x%X", kata(0x8050E430u), kata(0x8050E434u),
                 kata(0x8050E438u), kata(0x8050E43Cu), kata(0x8050E440u), kata(0x809023A8u + 356));
        uint32_t p = kata(0x809023A8u + 336);
        for (int i = 0; i < 48 && guest_ptr(p, 16); i++) {   // {arsip, ofs, ukuran} little-endian lalu isinya
            const uint32_t arsip = balik(p), ukuran = balik(p + 8);
            if (arsip == 0x7FFF || ukuran > 0x2000000) break;
            host_log("[galat] paket: arsip=%u ofs=0x%X ukuran=0x%X isi=%08X", arsip, balik(p + 4), ukuran, kata(p + 12));
            p += ((ukuran >> 2) + 3) * 4;
        }
    }
    __real_func_80333BB4(c);
}

// shdUnpack(sumber, tujuan): pembongkar data game. Versi hasil rekompilasi memeriksa alamat di setiap byte dan menahan
// seluruh game sampai selesai; yang ini bekerja langsung di RAM dan memberi celah tiap 64 KB.
ASLI(80333C5C)
extern "C" void __wrap_func_80333C5C(CpuContext *c) {
    auto ujung = [](uint32_t a) { return a >= 0x80000000u && a < 0x81800000u ? 0x81800000u : a >= 0x90000000u && a < 0x94000000u ? 0x94000000u : 0u; };
    const uint32_t asal = c->gpr[3], tujuan = c->gpr[4], ujungAsal = ujung(asal), ujungTujuan = ujung(tujuan);
    if (!ujungAsal || !ujungTujuan) { __real_func_80333C5C(c); return; }
    const uint8_t *const s0 = guest_ptr(asal, 1), *s = s0, *const sz = s0 + (ujungAsal - asal);
    uint8_t *const d0 = const_cast<uint8_t *>(guest_ptr(tujuan, 1)), *d = d0, *const dz = d0 + (ujungTujuan - tujuan);
    if (s[0] == 0xFC && s[1] == 0xAA && s[2] == 0x55 && s[3] == 0xA7) s += 12;
    bool rusak = false;
    // maju byte demi byte seperti aslinya bila rentangnya bertumpuk (deret berulang)
    auto salin = [&](const uint8_t *p, uint32_t n) {
        if (n > size_t(dz - d)) { rusak = true; return; }
        if (p + n <= d || d + n <= p) std::memcpy(d, p, n);
        else for (uint32_t i = 0; i < n; i++) d[i] = p[i];
        d += n;
    };
    const uint8_t *celah = d, *const awal = d0 - (tujuan & 0x0FFFFFFFu);   // awal wilayah RAM tujuan
    while (!rusak && sz - s >= 4) {
        if (d - celah >= 65536) { celah = d; sela(c); }
        const uint32_t k = *s++;
        if (!k) break;
        if (k & 0x80) {
            const uint8_t *p = d - ((k & 0x1F) << 8 | *s++);
            uint32_t n = (k >> 5 & 3) + 4;
            if (p < awal) { rusak = true; break; }
            salin(p, n);
            for (p += n; !rusak && (*s & 0xE0) == 0x60; p += n) salin(p, n = *s++ & 0x1F);
        } else if (k & 0x40) {
            uint32_t n = k & 0x0F;
            if (k & 0x10) n = n << 8 | *s++;
            n += 4;
            if (n > size_t(dz - d)) { rusak = true; break; }
            std::memset(d, *s++, n);
            d += n;
        } else {
            uint32_t n = k & 0x1F;
            if (k & 0x20) n = n << 8 | *s++;
            if (n > size_t(sz - s)) { rusak = true; break; }
            salin(s, n);
            s += n;
        }
    }
    if (rusak) host_log("[galat] data terkompresi rusak di 0x%08X", asal);
    const uint32_t akhirAsal = asal + uint32_t(s - s0), akhirTujuan = tujuan + uint32_t(d - d0);
    MemoryInline::Write32Slow(0x8050E410u, akhirAsal);
    MemoryInline::Write32Slow(0x8050E414u, akhirTujuan);
    MemoryInline::Write32Slow(0x8050E418u, akhirTujuan - tujuan);
    c->gpr[3] = akhirAsal;
    c->gpr[4] = akhirTujuan;
}

// akhir minigame: set_score__19MAPCLS_MINIGAME_00NFv (cheat.inc)
ASLI(801A80D0)
ASLI(801AA97C)
ASLI(801AD878)
ASLI(801AF9CC)
ASLI(80194CF8)
ASLI(80247130)
ASLI(8024B16C)
ASLI(8024DCE4)
ASLI(8024399C)
extern "C" void __wrap_func_801A80D0(CpuContext *c) { minigame_selesai(c, 1, __real_func_801A80D0, config().minigame); }
extern "C" void __wrap_func_801AA97C(CpuContext *c) { minigame_selesai(c, 2, __real_func_801AA97C, config().minigame); }
extern "C" void __wrap_func_801AD878(CpuContext *c) { minigame_selesai(c, 3, __real_func_801AD878, config().minigame); }
extern "C" void __wrap_func_801AF9CC(CpuContext *c) { minigame_selesai(c, 4, __real_func_801AF9CC, config().minigame); }
extern "C" void __wrap_func_80194CF8(CpuContext *c) { minigame_selesai(c, 5, __real_func_80194CF8, config().minigame); }
extern "C" void __wrap_func_80247130(CpuContext *c) { minigame_selesai(c, 6, __real_func_80247130, config().minigame); }
extern "C" void __wrap_func_8024B16C(CpuContext *c) { minigame_selesai(c, 7, __real_func_8024B16C, config().minigame); }
extern "C" void __wrap_func_8024DCE4(CpuContext *c) { minigame_selesai(c, 8, __real_func_8024DCE4, config().minigame); }
extern "C" void __wrap_func_8024399C(CpuContext *c) { minigame_selesai(c, 9, __real_func_8024399C, config().minigame); }

// gauge hissatsu: energy_shoot_power__FP6_PWORK (cheat.inc)
ASLI(800B02F0)
extern "C" void __wrap_func_800B02F0(CpuContext *c) { gauge_hissatsu(c, __real_func_800B02F0, config().gauge); }
