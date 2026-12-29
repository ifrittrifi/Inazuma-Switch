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
static void uji_minigame(CpuContext *c);
static void uji_tim(CpuContext *c);
static void uji_jurus(CpuContext *c);
static void uji_toko_ikatan(CpuContext *c);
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
    if (static bool sudah; !sudah) { sudah = true; uji_minigame(c); uji_tim(c); uji_jurus(c); uji_toko_ikatan(c); }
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

// cheat auto_win_minigame: objek minigame buatan dinilai oleh set_score dan res_cal_rank asli game, sekali saat video diputar
static void uji_minigame(CpuContext *c) {
    static const struct { void (*asli)(CpuContext *); uint32_t jumlah; } kUji[9] = {
        {__real_func_801A80D0, 25448}, {__real_func_801AA97C, 25508}, {__real_func_801AD878, 25520}, {__real_func_801AF9CC, 25460}, {__real_func_80194CF8, 33288},
        {__real_func_80247130, 40184}, {__real_func_8024B16C, 25484}, {__real_func_8024DCE4, 25460}, {__real_func_8024399C, 25520}};
    constexpr uint32_t kObjek = 0x81000000u, kParam = kObjek + 0xB000u, kTeks = kObjek + 0xD000u, kUkuran = 0x13000u, kTabel = 0x805130B8u + 264u;
    uint8_t *ram = const_cast<uint8_t *>(guest_ptr(kObjek, kUkuran));
    const std::vector<uint8_t> simpan(ram, ram + kUkuran);
    const uint32_t tabel = rd32(kTabel);
    const CpuContext awal = *c;
    int salah = 0, kalahAsli = 0, jumlah = 0;
    for (uint32_t n = 1; n <= 9; n++)
        for (int mode = 0; mode <= 4; mode++)
            for (int susunan = 0; susunan < 3; susunan++)       // manusia satu; dua manusia; skor manusia sudah terbaik
                for (int cheat = 0; cheat < 2; cheat++) {
                    memset(ram, 0, kUkuran);
                    const bool waktu = n == 4;
                    const uint32_t pemain = mode == 2 ? 2 : 4, manusia = susunan == 1 && mode != 2 ? 2 : 1;
                    auto w8 = [](uint32_t a, uint8_t v) { MemoryInline::Write8Slow(a, v); };
                    w8(kObjek + 5, mode); w8(kObjek + 14, pemain); w8(kObjek + 15, pemain);
                    wr32(kObjek + 148, kParam);
                    for (uint32_t i = 0; i < 0x2000; i += 4) wr32(kParam + i, waktu ? 0 : 99999999);   // ambang yang tidak tercapai
                    for (uint32_t i = 0; i < 0x6000 - 16; i += 4) wr32(kTeks + i, kTeks + 0x5FF0);
                    wr32(kTeks + 0x5FF0, 0x25642E25); wr32(kTeks + 0x5FF4, 0x64000000);               // "%d.%d"
                    wr32(kTabel, kTeks);
                    wr32(kObjek + kUji[n - 1].jumlah, pemain);
                    for (uint32_t i = 0; i < pemain; i++) {
                        const bool com = i >= manusia;
                        const int32_t s = com ? 30 + int(i) : susunan == 2 ? 90 : 3 + int(i);
                        w8(kObjek + 22 + i, com);
                        wr32(kObjek + kMgSkor[n - 1] + i * 4, waktu ? (200 - s) * 192 + 50 : s);
                    }
                    c->gpr[3] = kObjek;
                    minigame_selesai(c, n, kUji[n - 1].asli, cheat != 0);
                    const uint32_t nilai = rd8(kObjek + 189);
                    c->gpr[3] = kObjek;
                    ios_reply(c, 0x8019B8C0u, kObjek, 0);           // res_cal_rank
                    int terbaik = 0;                                // manusia yang kalah dari COM
                    for (uint32_t i = 0; i < manusia; i++) terbaik += rd8(kObjek + 728 + i) >= manusia;
                    const int32_t a = rd32(kObjek + 712), b = rd32(kObjek + 716);
                    const bool caravan = mode != 2 || (waktu ? a < b : a > b);
                    const bool urut = manusia < 2 || (waktu ? a > b : a < b);   // urutan antar manusia tidak berubah
                    jumlah += cheat;
                    if (!cheat) kalahAsli += nilai == 3;
                    else if (nilai != 0 || !urut || (mode >= 2 && (terbaik || !caravan))) {
                        salah++;
                        host_log("[uji] minigame %u mode %d susunan %d SALAH: nilai=%u kalah=%d skor=%d/%d", n, mode, susunan, nilai, terbaik, a, b);
                    }
                    *c = awal;
                }
    wr32(kTabel, tabel);
    memcpy(ram, simpan.data(), kUkuran);
    host_log("[uji] minigame: %d kasus, %d salah; tanpa cheat %d kasus bernilai terendah", jumlah, salah, kalahAsli);
}

// cheat unlock_all_teams: tim yang terkunci di save baru harus dinyatakan terbuka oleh fungsi game sendiri
static int tim_terbuka(CpuContext *c) {
    int n = 0;
    for (uint32_t i = 0; i < 24; i++) {
        const CpuContext awal = *c;
        c->gpr[3] = rd32(rd32(kGlobal - 23244u) + 7696u + i * 4u);
        TranslatedFunctionRegistry::FindByAddressPtr(0x800B9E78u)->rawCpuInvoker(c);   // MatchSetting_IsTeamUse
        n += c->gpr[3] == 1;
        *c = awal;
    }
    return n;
}
static void uji_tim(CpuContext *c) {
    const uint32_t b1 = kSave + 28u + (67u >> 5) * 4u, b2 = kSave + 28u + (73u >> 5) * 4u;   // tim 18 dan 24
    const uint32_t s1 = rd32(b1), kata = rd32(kTimDipakai);
    wr32(b1, s1 & ~(1u << (67u & 31u)));
    const uint32_t s2 = rd32(b2);
    wr32(b2, s2 & ~(1u << (73u & 31u)));
    ios_reply(c, 0x800BC204u, 0, 0);                    // MatchSetting_SetSelectTeam, seperti saat save dimuat
    const int sebelum = tim_terbuka(c);
    BukaTim();
    host_log("[uji] tim terbuka: %d dari 24, dengan cheat %d", sebelum, tim_terbuka(c));
    if (!config().tim) { wr32(b2, s2); wr32(b1, s1); wr32(kTimDipakai, kata); }
}

// cheat unlock_all_hisatsu: daftar jurus tiap karakter disusun oleh fungsi game sendiri (layar atur jurus)
static void uji_jurus(CpuContext *c) {
    constexpr uint32_t kDaftar = 0x81000000u, kUkuran = 1024u;
    const uint32_t tabel = rd32(kGlobal - 23212u), jurus = rd32(kGlobal - 17632u);
    host_log("[uji] jurus: tabel karakter 0x%08X, tabel jurus 0x%08X (%u), save %u", tabel, jurus, rd32(kGlobal - 17596u), rd32(kSave + 4u));
    if (!tabel || !jurus) return;
    uint8_t *ram = const_cast<uint8_t *>(guest_ptr(kDaftar, kUkuran)), *save = const_cast<uint8_t *>(guest_ptr(kSave, 28u + 512u));
    const std::vector<uint8_t> simpan(ram, ram + kUkuran), simpanSave(save, save + 28u + 512u);
    auto susun = [&](uint32_t id, uint32_t cek) {      // genWazalist(daftar, karakter, hanya yang terbuka, miximax)
        const CpuContext awal = *c;
        c->gpr[3] = kDaftar; c->gpr[4] = id; c->gpr[5] = cek; c->gpr[6] = 0;
        TranslatedFunctionRegistry::FindByAddressPtr(0x800F8B14u)->rawCpuInvoker(c);
        *c = awal;
        int n = 0;
        for (uint32_t i = 0; i < 16; i++) n += rd16(kDaftar + i * 2u);
        return n;
    };
    int karakter = 0, semua = 0, kini = 0, tertutup = 0, buka = 0, kurang = 0;
    for (int tahap = 0; tahap < 3; tahap++) {
        if (tahap == 1) for (uint32_t id = 1; id < 500; id++) {
            const uint32_t n = 2116u + id, a = kSave + 28u + (n >> 5) * 4u;
            wr32(a, rd32(a) & ~(1u << (n & 31u)));
        }
        if (tahap == 2) IsiSave(config());
        for (uint32_t id = 1; id < 412; id++) {
            if (!KarakterSah(tabel, id)) continue;
            const int ada = susun(id, 1);
            if (tahap == 0) { kini += ada; continue; }
            if (tahap == 1) { tertutup += ada; continue; }
            const int punya = susun(id, 0);
            karakter++; semua += punya; buka += ada;
            if (ada != punya) { kurang++; if (kurang < 20) host_log("[uji] jurus karakter %u: %d dari %d", id, ada, punya); }
        }
    }
    host_log("[uji] jurus: %d karakter, %d jurus; terbuka: save ini %d, semua ditutup %d, sesudah cheat %d; %d karakter kurang (cheat %d)",
             karakter, semua, kini, tertutup, buka, kurang, config().jurus);
    // Mixi Max: init__18stHissatsuWazaData menyalin bendera save ke PLAYER_DEF + 280 (24, 25, 28), dan game memeriksa jurusnya
    auto mixi = [&]() {
        int siap = 0, jurusSiap = 0, baris = 0;
        for (uint32_t i = 0; i < 23 && int16_t(rd16(kTabelMixi + i * 12u)) > 0; i++, baris++) {
            const uint32_t e = kTabelMixi + i * 12u, id = rd16(e), def = tabel + id * 328u, lama = rd32(def + 280u);
            const CpuContext awal = *c;
            c->gpr[3] = kDaftar; c->gpr[4] = def; c->gpr[5] = 1;
            TranslatedFunctionRegistry::FindByAddressPtr(0x800F92D8u)->rawCpuInvoker(c);
            *c = awal;
            siap += rd32(def + 280u) >> (rd16(e + 2u) ? 25 : 24) & 1u;
            wr32(def + 280u, lama);
            c->gpr[3] = rd16(e + 8u);
            TranslatedFunctionRegistry::FindByAddressPtr(0x80042A50u)->rawCpuInvoker(c);   // Savedata_ChkMixiMaxWazaEnableFlag
            jurusSiap += c->gpr[3] == 1;
            *c = awal;
        }
        host_log("[uji] Mixi Max: %d dari %d terbuka di layar jurus, %d jurusnya terbuka", siap, baris, jurusSiap);
    };
    const std::vector<uint8_t> simpanMixi(ram, ram + kUkuran);
    std::vector<uint32_t> bendera;
    for (uint32_t id = 0; id < 412; id++) { const uint32_t a = kSave + 0x10000u - 21132u + id * 60u; bendera.push_back(rd32(a)); wr32(a, rd32(a) & ~112u); }
    mixi();
    IsiSave(config());
    mixi();
    for (uint32_t id = 0; id < 412; id++) wr32(kSave + 0x10000u - 21132u + id * 60u, bendera[id]);
    memcpy(ram, simpan.data(), kUkuran);
    memcpy(save, simpanSave.data(), simpanSave.size());
}

// cheat unlock_all_item_shop dan max_all_bond, dinilai oleh fungsi game sendiri. Memori dikembalikan sesudahnya.
static void uji_toko_ikatan(CpuContext *c) {
    auto panggil = [&](uint32_t f, uint32_t a, uint32_t b = 0, uint32_t d = 0) {
        const CpuContext awal = *c;
        c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d; c->gpr[6] = 0; c->gpr[7] = 0;
        TranslatedFunctionRegistry::FindByAddressPtr(f)->rawCpuInvoker(c);
        const uint32_t r = c->gpr[3];
        *c = awal;
        return r;
    };
    const uint32_t data = rd32(kGlobal - 17464u), daftar = data ? rd32(data + 20u) : 0, jumlah = data ? rd32(data + 24u) : 0;
    host_log("[uji] toko: data 0x%08X daftar 0x%08X jumlah %u", data, daftar, jumlah);
    if (!daftar || jumlah > 200) return;
    constexpr uint32_t kKerja = 0x80894620u, kObjek = 0x81000000u;
    struct Simpan { uint8_t *p; std::vector<uint8_t> isi; };
    std::vector<Simpan> simpan;
    for (auto [a, n] : {std::pair<uint32_t, uint32_t>{kKerja, 64}, {kObjek, 2048}, {daftar, jumlah * 28u}, {kSave, 427328u}}) {
        uint8_t *p = const_cast<uint8_t *>(guest_ptr(a, n));
        simpan.push_back({p, std::vector<uint8_t>(p, p + n)});
    }
    wr32(kKerja + 52u, jumlah); wr32(kKerja + 56u, daftar);
    for (uint32_t i = 0; i < jumlah; i++) {
        const uint32_t e = daftar + i * 28u;
        host_log("[uji] toko %u: jenis %d nomor %d harga %d batas %d syarat %d/%d %d/%d", i, int16_t(rd16(e)), int16_t(rd16(e + 2)), int16_t(rd16(e + 16)),
                 int16_t(rd16(e + 18)), int16_t(rd16(e + 20)), int16_t(rd16(e + 22)), int16_t(rd16(e + 24)), int16_t(rd16(e + 26)));
    }
    auto hitung = [&](const char *kapan) {
        wr32(kObjek + 164u, kObjek + 1024u);
        panggil(0x801ED418u, kObjek);                       // _ListRenew: daftar yang tampil
        int beli = 0;
        for (uint32_t i = 0; i < jumlah; i++) {
            const uint32_t e = daftar + i * 28u;
            beli += panggil(rd16(e) == 0 ? 0x80042E94u : 0x800430ACu, uint32_t(int32_t(int16_t(rd16(e + 2)))), 0);
        }
        host_log("[uji] toko %s: tampil %d, boleh dibeli %d, dari %u", kapan, rd16(kObjek + 152u), beli, jumlah);
    };
    for (uint32_t n = 1771; n < 1803; n++) { const uint32_t a = kSave + 28u + (n >> 5) * 4u; wr32(a, rd32(a) & ~(1u << (n & 31u))); }
    for (uint32_t n = 1837; n < 1881; n++) { const uint32_t a = kSave + 28u + (n >> 5) * 4u; wr32(a, rd32(a) & ~(1u << (n & 31u))); }
    hitung("tanpa cheat");
    if (config().toko) BukaToko();
    hitung("dengan cheat");

    const uint32_t tabel = rd32(kGlobal - 23212u);
    auto ikatan = [&](const char *kapan) {
        int maks = 0, pasangan = 0, lain = 0;
        for (uint32_t a = 1; a < 412; a++) for (uint32_t b = 1; b < a; b++) {
            const int v = int16_t(rd16(panggil(0x80042368u, a, b)));
            if (KarakterSah(tabel, a) && KarakterSah(tabel, b)) { pasangan++; maks += v == 100; }
            else lain += v == 100;
        }
        host_log("[uji] ikatan %s: %d dari %d pasangan bernilai 100, di luar itu %d", kapan, maks, pasangan, lain);
    };
    for (uint32_t i = 0; i < 85077u; i++) wr32(kSave + 0x10000u + 3588u + i * 4u, 0);
    panggil(0x800423B8u, 1, 2, 7000);                       // Savedata_AddKizuna milik game: apa hasilnya bila pengalaman penuh
    const uint32_t k = panggil(0x80042368u, 1, 2);
    host_log("[uji] ikatan lewat game: nilai %d pengalaman %d", int16_t(rd16(k)), int16_t(rd16(k + 2)));
    wr32(k, 0);
    ikatan("tanpa cheat");
    const uint64_t t0 = host_us();
    int putaran = 0;
    for (; config().ikatan && putaran < 13; putaran++) MaksIkatan(tabel);
    const uint64_t t1 = host_us();
    ikatan("dengan cheat");
    const uint64_t t2 = host_us();
    for (int i = 0; config().ikatan && i < 13; i++) MaksIkatan(tabel);
    host_log("[uji] ikatan: %d putaran %llu us, sesudah penuh %llu us", putaran, (unsigned long long)(t1 - t0), (unsigned long long)(host_us() - t2));
    for (const Simpan &s : simpan) memcpy(s.p, s.isi.data(), s.isi.size());
}

// cheat hissatsu_gauge_reduce: sekali di pertandingan, fungsi gauge asli dijalankan untuk pemain manusia sampai tiap level
static void uji_gauge(CpuContext *c) {
    uint32_t pw = 0;
    for (uint32_t i = 0; i < 22 && !pw; i++) {
        const uint32_t p = kPemain + i * 256u, sisi = rd8(p + 128u);
        if (sisi < 2 && rd32(kSisiManusia + sisi * 4u) && rd8(p + 144u) == 4 && rd16(0x807A2408u + 0x10000u - 28384u + rd8(p + 130u) * 16u)) pw = p;
    }
    const uint32_t e = pw ? CariEntri(rd8(pw + 46u), int16_t(rd16(pw + 68u))) : 0;
    host_log("[uji] gauge: pemain 0x%08X entri 0x%08X lama frame %g laju %d %d %d", pw, e, rdf(0x809025E8u), int8_t(rd8(kGlobal - 15806u)), int8_t(rd8(kGlobal - 15805u)), int8_t(rd8(kGlobal - 15804u)));
    if (!e) return;
    uint8_t *ram = const_cast<uint8_t *>(guest_ptr(pw, 256));
    const std::vector<uint8_t> simpan(ram, ram + 256);
    const uint32_t tanda = rd32(e + 280u);
    const uint16_t petir = rd16(kPoin + rd8(pw + 46u) * 192u + rd32(e + 4u) * 12u);
    const float lama = rdf(0x809025E8u);
    for (int penuh = 1; penuh >= 0; penuh--)        // penuh = lightning gauge dan TP cukup
        for (double persen : {-1.0, 100.0, 80.0, 50.0, 20.0, 1.0, 0.0}) {
            wrf(pw + 228u, 0); MemoryInline::Write8Slow(pw + 146u, 0);
            wr32(e + 280u, penuh ? tanda | kKunci : tanda & ~kKunci);
            if (!penuh) wr16(kPoin + rd8(pw + 46u) * 192u + rd32(e + 4u) * 12u, 0);
            int frame[7] = {}, lompat = 0, akhir = 0;
            for (int n = 1; n <= 4000; n++) {
                const CpuContext awal = *c;
                c->gpr[3] = pw;
                gauge_hissatsu(c, __real_func_800B02F0, persen);
                *c = awal;
                const int lv = std::min<int>(rdf(pw + 228u), 6);
                lompat += lv > akhir + 1;
                for (int k = akhir + 1; k <= lv; k++) frame[k] = n;
                akhir = std::max(akhir, lv);
            }
            host_log("[uji] gauge %s persen %g: frame sampai Lv1 %d Lv2 %d Lv3 %d penuh %d, melompat %d, lama frame utuh %d", penuh ? "boleh" : "lightning kosong", persen,
                     frame[3], frame[4], frame[5], frame[6], lompat, rdf(0x809025E8u) == lama);
        }
    memcpy(ram, simpan.data(), 256);
    wr32(e + 280u, tanda);
    wr16(kPoin + rd8(pw + 46u) * 192u + rd32(e + 4u) * 12u, petir);
}
ASLI(800B1B74)
extern "C" void __wrap_func_800B1B74(CpuContext *c) {     // calc_mixi_power, tiap frame pertandingan
    static int n;
    if (rd32(kJeda) == 0 && ++n == 120) uji_gauge(c);
    __real_func_800B1B74(c);
}
