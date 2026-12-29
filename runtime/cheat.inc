// Cheat dari config.ini. Alamat dan rumus dari kode game: MI_calGenkiPoint, MI_addGenkiPoint, MI_addInazmaPoint,
// MI_calTensionGauge, energy_shoot_power, set_score (MAPCLS_MINIGAME_001-009), tkResultExe, res_cal_rank, Savedata_SetPlayerFlag, Savedata_SetWazaEnableFlag_PlyID, GetMiximaxData, _ListRenew__16ClubroomMenuItem, Savedata_getPlayeData_KizunaData, Savedata_AddKizuna, ChkPlyIDEnableScout, MatchSetting_SetSelectTeam.
//   lightning gauge = InazmaPoint (per pemain di lapangan), fire gauge = TensionGauge (per tim), TP = GenkiPoint.
// Disertakan dari guest.cpp.
namespace {
uint32_t rd32(uint32_t a) { return MemoryInline::Read32Slow(a); }
uint16_t rd16(uint32_t a) { return MemoryInline::Read16Slow(a); }
uint8_t rd8(uint32_t a) { return MemoryInline::Read8Slow(a); }
void wr32(uint32_t a, uint32_t v) { MemoryInline::Write32Slow(a, v); }
void wr16(uint32_t a, uint16_t v) { MemoryInline::Write16Slow(a, v); }
float rdf(uint32_t a) { return MemoryInline::ReadFloat32Slow(a); }
void wrf(uint32_t a, float v) { MemoryInline::WriteFloat32Slow(a, v); }

// ---- Regen selama pertandingan ----

constexpr uint32_t kGlobal = 0x805230B8u;       // 0x805130B8 + 0x10000
constexpr uint32_t kJeda = 0x807ACE14u;         // 0 = berjalan; fungsi gauge asli memakai syarat yang sama
constexpr uint32_t kTukarUi = 0x807ACE00u;      // MM_getUiTm
constexpr uint32_t kSisiManusia = 0x807A241Cu;  // per sisi, 0 = COM
constexpr uint32_t kTensiDipakai = 0x807AA218u; // per sisi, 1 = sedang dipakai
constexpr uint32_t kPoin = 0x807ACC2Cu;         // [tim][16] x 12: InazmaPoint, TP, TP maks (s16)
constexpr uint32_t kTensi = 0x807ACDACu;        // [ui] x 8: s32, f32
constexpr uint32_t kPemain = 0x8051F7A8u;       // 22 PWORK x 256
constexpr uint32_t kKunci = 0x00200000u;        // game sendiri tidak mengubah TP/InazmaPoint pemain ini

float g_sisaPetir[2][16], g_sisaTp[2][16];

// Bagian pecahan disimpan, jadi 5% dari 99 tetap tepat dalam jangka panjang.
void Tambah(uint32_t alamat, int maksimum, double persen, float& sisa) {
    const int kini = static_cast<int16_t>(rd16(alamat));
    if (maksimum <= 0 || kini >= maksimum) {
        sisa = 0;
        return;
    }
    const double total = maksimum * persen / 100.0 + sisa;
    const int utuh = static_cast<int>(total);
    sisa = static_cast<float>(total - utuh);
    wr16(alamat, static_cast<uint16_t>(std::min(kini + utuh, maksimum)));
}

uint32_t CariEntri(uint32_t tim, int32_t plyid) {
    const uint32_t awal = rd32(kGlobal - 23208u + tim * 4u);
    for (uint32_t i = 0; awal != 0 && i < 16; ++i) {
        const uint32_t e = awal + i * 328u;
        const int32_t id = static_cast<int32_t>(rd32(e));
        if (id == 0) break;
        if (id == plyid) return e;
    }
    return 0;
}

void IsiSedetik(const Config& s) {
    const uint32_t param = rd32(kGlobal - 23244u);
    if (param == 0) {
        return;
    }
    bool timManusia[2] = {};
    for (uint32_t i = 0; i < 22; ++i) {
        const uint32_t pw = kPemain + i * 256u;
        const uint32_t tim = rd8(pw + 46u), sisi = rd8(pw + 128u);
        const int32_t plyid = static_cast<int16_t>(rd16(pw + 68u));
        if (tim > 1 || sisi > 1 || plyid <= 0 || rd32(kSisiManusia + sisi * 4u) == 0) {
            continue;
        }
        timManusia[tim] = true;
        if (s.petir <= 0 || rd8(pw + 144u) != 4 || rd8(pw + 145u) != 4) {
            continue;
        }
        const uint32_t e = CariEntri(tim, plyid);
        if (e == 0 || (rd32(e + 280u) & kKunci) != 0) {
            continue;
        }
        const uint32_t idx = rd32(e + 4u);
        if (idx < 16) {
            Tambah(kPoin + tim * 192u + idx * 12u, static_cast<int32_t>(rd32(param + 8244u)), s.petir,
                   g_sisaPetir[tim][idx]);
        }
    }
    for (uint32_t tim = 0; tim < 2 && s.tp > 0; ++tim) {
        const uint32_t awal = rd32(kGlobal - 23208u + tim * 4u);
        for (uint32_t i = 0; timManusia[tim] && awal != 0 && i < 16; ++i) {
            const uint32_t e = awal + i * 328u;
            if (rd32(e) == 0) break;
            const uint32_t idx = rd32(e + 4u);
            if (idx >= 16 || (rd32(e + 280u) & kKunci) != 0) continue;
            const uint32_t baris = kPoin + tim * 192u + idx * 12u;
            Tambah(baris + 2u, static_cast<int16_t>(rd16(baris + 4u)), s.tp, g_sisaTp[tim][idx]);
        }
    }
    for (uint32_t sisi = 0; sisi < 2 && s.api > 0; ++sisi) {
        if (rd32(kSisiManusia + sisi * 4u) == 0 || rd8(kTensiDipakai + sisi) != 0) {
            continue;
        }
        const uint32_t tukar = rd32(kTukarUi);
        const uint32_t gauge = kTensi + (tukar == 0 || tukar == 2 ? sisi : 1u - sisi) * 8u;
        const float maksimum = static_cast<float>(static_cast<int32_t>(rd32(param + 8240u)));
        const float isi = std::min(rdf(gauge + 4u) + maksimum * static_cast<float>(s.api / 100.0),
                                   maksimum);
        wrf(gauge + 4u, isi);
        wr32(gauge, static_cast<uint32_t>(static_cast<int32_t>(isi)));
    }
}

// ---- Unlock dan uang: ditulis ke data save yang sedang dimuat di memori ----
// Game menyalin data ini ke slot hanya saat menyimpan, jadi tanpa save perubahan hilang saat game ditutup
// atau slot dimuat ulang.

constexpr uint32_t kSave = 0x80526100u;          // g_Savedata_Usr
constexpr uint32_t kUkuranSave = 427328u;        // isi kata kedua bila data sudah dibuat atau dimuat

bool Pasang(uint32_t n) {
    const uint32_t alamat = kSave + 28u + (n >> 5) * 4u, bit = 1u << (n & 31u), kata = rd32(alamat);
    if ((kata & bit) != 0) {
        return false;
    }
    wr32(alamat, kata | bit);
    return true;
}

void PasangJurus(int32_t id) {
    if (id > 0 && id < 500) {
        Pasang(2116u + static_cast<uint32_t>(id));
    }
}

// Savedata_SetWazaEnableFlag_PlyID: jurus bawaan pemain ikut terbuka, sama seperti saat direkrut di Scout.
void BukaJurusPemain(int32_t id) {
    const uint32_t set = kSave + 0x60000u + 16556u + static_cast<uint32_t>(id) * 34u;
    for (uint32_t i = 0; i < 17; ++i) {
        PasangJurus(static_cast<int16_t>(rd16(set + i * 2u)));
    }
    PasangJurus(static_cast<int16_t>(rd16(kSave + 0x10000u - 21088u + static_cast<uint32_t>(id) * 60u)));
    const uint32_t tabel = rd32(kGlobal - 17632u);
    const int32_t jumlah = std::min(static_cast<int32_t>(rd32(kGlobal - 17596u)), 500);
    for (int32_t w = 1; tabel != 0 && w < jumlah; ++w) {
        const uint32_t e = tabel + static_cast<uint32_t>(w) * 140u;
        for (uint32_t i = 0; rd16(e + 132u) != 0 && i < 10; ++i) {
            const int32_t pemilik = static_cast<int16_t>(rd16(e + 26u + i * 2u));
            if (pemilik == 0) break;
            if (pemilik == id) {
                PasangJurus(w);
                break;
            }
        }
    }
}

// Mixi Max: jurusnya tidak memakai bendera jurus, tetapi bendera di data karakter yang dipasang game sesudah syaratnya
// dipenuhi (Result_CollectPlayerResult, chk_wazget_ex): 16 = Mixi Max pertama, 32 = kedua, 64 = jurus 407.
// Tabel di kode mod: karakter, nomor Mixi Max, tiga data lain, dua jurus; tiap baris 6 x s16.
constexpr uint32_t kTabelMixi = 0x809E02BCu;

void BukaMixiMax() {
    int baru = 0;
    for (uint32_t i = 0; i < 23; ++i) {
        const uint32_t e = kTabelMixi + i * 12u;
        const int32_t id = static_cast<int16_t>(rd16(e));
        if (id <= 0 || id >= 412) break;
        const uint32_t bit = (rd16(e + 2u) == 0 ? 16u : 32u) | (rd16(e + 8u) == 407 || rd16(e + 10u) == 407 ? 64u : 0u);
        const uint32_t alamat = kSave + 0x10000u - 21132u + static_cast<uint32_t>(id) * 60u, kata = rd32(alamat);
        if ((kata | bit) != kata) {
            wr32(alamat, kata | bit);
            ++baru;
        }
    }
    if (baru != 0) {
        host_log("[cheat] %d Mixi Max dibuka", baru);
    }
}

// ChkPlyIDEnableScout: hanya karakter yang memang bisa direkrut (365 dari 411 baris tabel).
bool KarakterSah(uint32_t tabel, uint32_t id) {
    const uint32_t e = tabel + id * 328u;
    const uint32_t dasar = rd32(e);
    return dasar < 412 && (rd32(tabel + dasar * 328u + 280u) & 6u) == 0 && rd16(e + 272u) != 0 &&
           static_cast<int32_t>(rd32(e + 276u)) >= 0;
}

// Tim: bendera save 49 + nomor tim. Game memasangnya setelah tim itu dikalahkan di Caravan (Task_ChkExhibition), lalu
// menyalin semua bendera ke satu kata yang dibaca menu pilih tim (MatchSetting_SetSelectTeam, MatchSetting_IsTeamUse).
// Hanya nomor di daftar tim milik game (parameter + 7696, diakhiri 0) yang dibuka.
constexpr uint32_t kTimDipakai = 0x807AE880u;     // match_setting + 6528

void BukaTim() {
    const uint32_t param = rd32(kGlobal - 23244u);
    if (param == 0) {
        return;
    }
    uint32_t bit = 0;
    int baru = 0;
    for (uint32_t i = 0; i < 32; ++i) {
        const uint32_t tim = rd32(param + 7696u + i * 4u);
        if (tim == 0 || tim >= 32) break;
        baru += Pasang(49u + tim);
        bit |= 1u << tim;
    }
    const uint32_t kata = rd32(kTimDipakai);
    if ((kata | bit) != kata) {
        wr32(kTimDipakai, kata | bit);
    }
    if (baru != 0) {
        host_log("[cheat] %d tim dibuka (0x%08X menjadi 0x%08X)", baru, kata, kata | bit);
    }
}

// Toko: tiap baris (28 byte) punya jenis (0 barang, 1 seragam), nomor, lalu dua syarat {jenis, nilai} di +20 (muncul di
// daftar) dan +24 (boleh dibeli). Syarat jenis 0 = bendera "tersedia" sebuah barang, 1 = bendera cerita, selain itu selalu
// terpenuhi. Bendera milik barangnya dipasang seperti yang dilakukan toko sendiri. Syarat yang menunjuk ke hal lain diubah di
// tabel di memori saja, supaya kemajuan cerita di save tidak ikut berubah.
constexpr uint32_t kTabelSeragam = 0x804989A0u;   // {tim, seragam, ..} x s32, diakhiri tim 0

void BukaToko() {
    const uint32_t data = rd32(kGlobal - 17464u);
    if (data == 0) {
        return;
    }
    const uint32_t daftar = rd32(data + 20u), jumlah = std::min(rd32(data + 24u), 200u);
    int baru = 0;
    for (uint32_t i = 0; daftar != 0 && i < jumlah; ++i) {
        const uint32_t e = daftar + i * 28u;
        const int32_t jenis = static_cast<int16_t>(rd16(e)), id = static_cast<int16_t>(rd16(e + 2u));
        if (jenis == 0) {
            if (id >= 0 && id < 32) baru += Pasang(1771u + static_cast<uint32_t>(id));
        } else {
            for (uint32_t t = kTabelSeragam; id > 0 && static_cast<int32_t>(rd32(t)) > 0; t += 12u) {
                if (static_cast<int32_t>(rd32(t)) != id) continue;
                const int32_t seragam = static_cast<int32_t>(rd32(t + 4u));
                if (seragam >= 0 && seragam < 44) baru += Pasang(1837u + static_cast<uint32_t>(seragam));
                break;
            }
        }
        for (const uint32_t syarat : {e + 20u, e + 24u}) {
            const int32_t macam = static_cast<int16_t>(rd16(syarat)), nilai = static_cast<int16_t>(rd16(syarat + 2u));
            if (macam == 1 || (macam == 0 && nilai >= 0 && nilai != id)) {
                wr16(syarat, 2);
                ++baru;
            }
        }
    }
    if (baru != 0) {
        host_log("[cheat] toko: %d kunci dibuka dari %u barang", baru, jumlah);
    }
}

// Ikatan (kizuna): segitiga {s16 nilai, s16 pengalaman} per pasangan karakter. Nilai tertinggi 100, dan game berhenti
// menambah di sana; pengalaman paling banyak 7000. Dikerjakan sebagian tiap layar karena ada 66 ribu pasangan.
void MaksIkatan(uint32_t tabel) {
    constexpr uint32_t kIkatan = kSave + 0x10000u + 3588u, kBaris = 32u;
    static bool sah[412];
    static uint32_t baris;
    static int baru;
    if (tabel == 0) {
        return;
    }
    if (baris == 0) {
        for (uint32_t id = 1; id < 412; ++id) sah[id] = KarakterSah(tabel, id);
    }
    for (uint32_t n = 0; n < kBaris && baris < 412; ++n, ++baris) {
        if (!sah[baris]) continue;
        uint8_t* p = const_cast<uint8_t*>(guest_ptr(kIkatan + baris * (baris + 1u) / 2u * 4u, baris * 4u));
        for (uint32_t id = 1; p != nullptr && id < baris; ++id) {
            uint8_t* k = p + id * 4u;
            if (!sah[id] || static_cast<int16_t>(k[0] << 8 | k[1]) >= 100) continue;
            k[0] = 0; k[1] = 100;
            k[2] = 7000 >> 8; k[3] = 7000 & 0xFF;
            ++baru;
        }
    }
    if (baris >= 412) {
        if (baru != 0) host_log("[cheat] ikatan %d pasangan dimaksimalkan", baru);
        baris = 0;
        baru = 0;
    }
}

void IsiSave(const Config& s) {
    if (rd32(kSave + 4u) != kUkuranSave) {
        return;
    }
    if (s.uang >= 0) {
        wr32(kSave + 476u, static_cast<uint32_t>(s.uang));  // Savedata_SetInazmaPoint
    }
    if (s.tim) {
        BukaTim();
    }
    const uint32_t tabel = rd32(kGlobal - 23212u);
    for (uint32_t id = 1; s.karakter && tabel != 0 && id < 412; ++id) {
        const uint32_t milik = 103u + 2u * 416u + id;
        if ((rd32(kSave + 28u + (milik >> 5) * 4u) >> (milik & 31u) & 1u) != 0 || !KarakterSah(tabel, id)) {
            continue;
        }
        Pasang(103u + id);          // muncul di Scout
        Pasang(103u + 416u + id);   // sudah dilihat
        Pasang(milik);
        BukaJurusPemain(static_cast<int32_t>(id));
    }
    for (int32_t id = 1; s.jurus && id <= 476; ++id) {
        PasangJurus(id);
    }
    if (s.jurus) {
        BukaMixiMax();
    }
    if (s.toko) {
        BukaToko();
    }
    if (s.ikatan) {
        MaksIkatan(tabel);
    }
}

// ---- Minigame ----
// Kesembilan minigame berakhir lewat set_score masing-masing: skor tiap pemain disalin ke hasil, lalu nilai (0 = Platinum
// sampai 3 = Bronze) ditentukan dari skor total. Layar hasil memakai nilai itu saat latihan dan rekor, dan membandingkan
// skor antar pemain saat melawan COM (Caravan, versus, turnamen).
constexpr uint32_t kMgMode = 5u;        // 0 latihan, 1 rekor, 2 Caravan, 3 versus, 4 turnamen
constexpr uint32_t kMgPemain = 15u;     // jumlah pemain
constexpr uint32_t kMgCom = 22u;        // per pemain, 1 = COM
constexpr uint32_t kMgNilai = 189u;
constexpr uint32_t kMgSkor[9] = {25604, 25440, 25464, 25536, 25436, 25440, 25436, 25436, 25464};   // s32 per pemain
constexpr int64_t kMgSepersepuluh = 192;    // minigame 004: skor = waktu, terkecil menang, ditampilkan per 0,1 detik

void minigame_selesai(CpuContext* c, uint32_t nomor, void (*asli)(CpuContext*), bool menang) {
    const uint32_t mg = c->gpr[3];
    const bool waktu = nomor == 4;
    const uint32_t skor = mg + kMgSkor[nomor - 1], pemain = std::min<uint32_t>(rd8(mg + kMgPemain), 4u);
    const int mode = static_cast<int8_t>(rd8(mg + kMgMode));
    if (menang && mode >= 2) {
        // Semua pemain manusia digeser sama jauh sampai yang terendah pun mengungguli COM terbaik; urutan antar manusia tetap.
        const int64_t satuan = waktu ? -kMgSepersepuluh : 1;
        bool adaCom = false, adaManusia = false;
        int64_t com = 0, manusia = 0;       // dalam satuan: makin besar makin baik
        for (uint32_t i = 0; i < pemain; ++i) {
            const int64_t v = static_cast<int32_t>(rd32(skor + i * 4u));
            const int64_t n = waktu ? -(v / kMgSepersepuluh) : v;
            if (rd8(mg + kMgCom + i) != 0) {
                com = adaCom ? std::max(com, n) : n;
                adaCom = true;
            } else {
                manusia = adaManusia ? std::min(manusia, n) : n;
                adaManusia = true;
            }
        }
        const int64_t geser = adaCom && adaManusia ? std::max<int64_t>(com + 1 - manusia, 0) : 0;
        for (uint32_t i = 0; geser != 0 && i < pemain; ++i) {
            if (rd8(mg + kMgCom + i) == 0) {
                wr32(skor + i * 4u, static_cast<uint32_t>(static_cast<int32_t>(rd32(skor + i * 4u)) + geser * satuan));
            }
        }
    }
    asli(c);
    if (menang) {
        MemoryInline::Write8Slow(mg + kMgNilai, 0);
        host_log("[cheat] minigame %u dimenangkan (mode %d)", nomor, mode);
    }
}

// ---- Gauge hissatsu ----
// energy_shoot_power: selama tombol tembak ditahan, gauge pemain (PWORK+228, 0 sampai 6) naik lama frame x 0,1 x laju / 100;
// levelnya = bagian bulat, hissatsu Lv 1/2/3 terbuka di 3/4/5. Butuh gauge N% = naik 100/N kali lebih cepat, jadi lama
// frame yang dibaca fungsi itu dikalikan. Paling banyak satu level per frame, karena syarat TP diperiksa di tiap level.
void gauge_hissatsu(CpuContext* c, void (*asli)(CpuContext*), double persen) {
    constexpr uint32_t kLamaFrame = 0x809025E8u;    // shdwk + 56
    constexpr uint32_t kLaju = kGlobal - 15806u;    // s8: diam, bergerak, sudah Lv 1
    const uint32_t pw = c->gpr[3], sisi = rd8(pw + 128u);
    if (persen < 0 || persen >= 100 || sisi > 1 || rd32(kSisiManusia + sisi * 4u) == 0) {
        asli(c);
        return;
    }
    const float lama = rdf(kLamaFrame), isi = rdf(pw + 228u);
    const int laju = static_cast<int8_t>(rd8(kLaju + (isi >= 3.0f ? 2u : rdf(pw + 136u) > 0.0f ? 1u : 0u)));
    const double naik = lama * 0.1 * laju / 100.0;
    if (naik > 0) {
        const double batas = (std::floor(isi) + 1.5 - isi) / naik;
        wrf(kLamaFrame, static_cast<float>(lama * std::max(1.0, persen > 0 ? std::min(100.0 / persen, batas) : batas)));
    }
    asli(c);
    wrf(kLamaFrame, lama);
}

// tiap retrace, dari vi.inc
void cheat_tick() {
    static uint64_t terakhir = host_us(), terkumpul;
    const Config& s = config();
    const uint64_t kini = host_us(), selang = std::min<uint64_t>(kini - terakhir, 250000);
    terakhir = kini;
    if (s.karakter || s.jurus || s.tim || s.toko || s.ikatan || s.uang >= 0) {
        IsiSave(s);
    }
    if (s.petir <= 0 && s.api <= 0 && s.tp <= 0) {
        return;
    }
    if (rd32(kAdegan) != 3) {
        terkumpul = 0;
        return;
    }
    if (rd32(kJeda) != 0) {
        return;
    }
    terkumpul += selang;
    if (terkumpul >= 1000000) {
        terkumpul -= 1000000;
        IsiSedetik(s);
    }
}
}  // namespace
