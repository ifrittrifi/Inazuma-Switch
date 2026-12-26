// Cheat dan resolusi bawaan, diatur di config.toml ([cheat] dan [video] resolution).
// Alamat dan rumus dari kode game: MI_calGenkiPoint, MI_addGenkiPoint, MI_addInazmaPoint, MI_calTensionGauge,
// Savedata_SetPlayerFlag, Savedata_SetWazaEnableFlag_PlyID, ChkPlyIDEnableScout.
//   lightning gauge = InazmaPoint (per pemain di lapangan), fire gauge = TensionGauge (per tim), TP = GenkiPoint.
#include "hle_stubs.h"
#include "memory.h"
#include "runtime_config.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct Setelan {
    double petir = 0, api = 0, tp = 0;  // persen dari maksimum per detik; 0 = mati
    bool karakter = false, jurus = false;
    int64_t uang = -1;  // -1 = mati
};

constexpr const char* kKeteranganUang = "# Angka = jumlah uang (0 sampai 99999999), tanpa titik atau koma. false = mati.";

constexpr const char* kBagianCheat =
    "\n[cheat]\n"
    "# false = mati. Angka = persen dari nilai maksimum yang terisi tiap 1 detik.\n"
    "# Contoh: regen_tp = 5 artinya TP bertambah 5% dari TP maksimum per detik.\n"
    "regen_lightning_gauge = false\n"
    "regen_fire_gauge = false\n"
    "regen_tp = false\n"
    "# true = terbuka. Menjadi permanen setelah game di-save.\n"
    "unlock_all_character = false\n"
    "unlock_all_hissatsu = false\n"
    "# Angka = jumlah uang (0 sampai 99999999), tanpa titik atau koma. false = mati.\n"
    "money = false\n";

std::string Rapi(std::string s) {
    const size_t a = s.find_first_not_of(" \t\r\"'"), b = s.find_last_not_of(" \t\r\"'");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

double Persen(const std::string& nilai) {
    const double v = std::strtod(nilai.c_str(), nullptr);  // "false" dan "true" menjadi 0
    return std::isfinite(v) ? std::clamp(v, 0.0, 100.0) : 0.0;
}

// Hanya angka bulat; tulisan lain (false, 1.000, -5) berarti mati. Batas atas sama dengan Savedata_SetInazmaPoint.
int64_t Uang(const std::string& nilai) {
    if (nilai.empty() || nilai.find_first_not_of("0123456789") != std::string::npos) {
        return -1;
    }
    return nilai.size() > 12 ? 99999999 : std::min<int64_t>(std::strtoll(nilai.c_str(), nullptr, 10), 99999999);
}

// Membaca bagian [cheat] dan resolusi. Kunci lama resolution_multiplier diganti namanya menjadi resolution,
// dan yang belum ada di file ditambahkan.
Setelan Muat(double& resolusi) {
    const auto lokasi = RuntimeConfigFile::ResolveConfigPath();
    Setelan s;
    std::vector<std::string> isi;
    std::string bagian;
    bool adaCheat = false, adaResolusi = false, adaUang = false;
    size_t barisLama = 0, akhirVideo = 0;  // 1 + nomor baris, 0 = tidak ada
    std::string nilaiLama;
    {
        std::ifstream file(lokasi);
        for (std::string asli; std::getline(file, asli);) {
            isi.push_back(asli);
            const std::string baris = Rapi(asli.substr(0, asli.find('#')));
            if (baris.size() > 2 && baris.front() == '[' && baris.back() == ']') {
                bagian = Rapi(baris.substr(1, baris.size() - 2));
                adaCheat = adaCheat || bagian == "cheat";
                if (bagian == "video") akhirVideo = isi.size();
                continue;
            }
            const size_t sama = baris.find('=');
            if (sama == std::string::npos) {
                continue;
            }
            const std::string kunci = Rapi(baris.substr(0, sama)), nilai = Rapi(baris.substr(sama + 1));
            if (bagian == "video" && kunci == "resolution") {
                resolusi = std::strtod(nilai.c_str(), nullptr);
                adaResolusi = true;
            } else if (bagian == "video" && kunci == "resolution_multiplier") {
                barisLama = isi.size();
                nilaiLama = nilai;
            } else if (bagian != "cheat") {
                continue;
            } else if (kunci == "regen_lightning_gauge") s.petir = Persen(nilai);
            else if (kunci == "regen_fire_gauge") s.api = Persen(nilai);
            else if (kunci == "regen_tp") s.tp = Persen(nilai);
            else if (kunci == "unlock_all_character") s.karakter = nilai == "true";
            else if (kunci == "unlock_all_hissatsu") s.jurus = nilai == "true";
            else if (kunci == "money") {
                s.uang = Uang(nilai);
                adaUang = true;
            }
        }
    }
    if (adaCheat && adaUang && adaResolusi && barisLama == 0) {
        return s;
    }
    if (!adaResolusi) {
        // Nilai lama hanya dipakai bila file sudah pernah ditulis versi bercheat; sebelum itu isinya bawaan 1.0.
        const std::string nilai = adaCheat && !nilaiLama.empty() ? nilaiLama : "2";
        resolusi = std::strtod(nilai.c_str(), nullptr);
        const std::string baru = "resolution = " + nilai;
        if (barisLama != 0) {
            isi[barisLama - 1] = baru;
        } else if (akhirVideo != 0) {
            isi.insert(isi.begin() + static_cast<std::ptrdiff_t>(akhirVideo), baru);
        } else {
            isi.insert(isi.end(), {"", "[video]", baru});
        }
    } else if (barisLama != 0) {
        isi.erase(isi.begin() + static_cast<std::ptrdiff_t>(barisLama) - 1);
    }
    if (adaCheat && !adaUang) {
        const auto judul = std::find_if(isi.begin(), isi.end(), [](const std::string& baris) {
            const std::string b = Rapi(baris.substr(0, baris.find('#')));
            return b.size() > 2 && b.front() == '[' && b.back() == ']' && Rapi(b.substr(1, b.size() - 2)) == "cheat";
        });
        isi.insert(judul + 1, {kKeteranganUang, "money = false"});
    }
    std::ofstream file(lokasi, std::ios::trunc);
    for (const std::string& baris : isi) {
        file << baris << '\n';
    }
    if (!adaCheat) {
        file << kBagianCheat;
    }
    return s;
}

// Dipanggil pertama kali sesudah config.toml dibuat atau dibaca runtime.
const Setelan& Cheat() {
    static const Setelan setelan = [] {
        auto& config = RuntimeConfigFile::Mutable();
        double resolusi = 2.0;
        const Setelan s = Muat(resolusi);
        // Renderer Switch memakai graphics.efb_scale (1 atau 2, 0 = ikut layar).
        if (!config.efbScale) {
            config.efbScale = static_cast<int32_t>(std::lround(std::clamp(resolusi, 0.0, 9.0)));
        }
        return s;
    }();
    return setelan;
}

// ---- Regen selama pertandingan ----

constexpr uint32_t kGlobal = 0x805230B8u;       // 0x805130B8 + 0x10000
constexpr uint32_t kAdegan = 0x8050C42Cu;       // 3 = pertandingan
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
    const int kini = static_cast<int16_t>(Memory::Read16(alamat));
    if (maksimum <= 0 || kini >= maksimum) {
        sisa = 0;
        return;
    }
    const double total = maksimum * persen / 100.0 + sisa;
    const int utuh = static_cast<int>(total);
    sisa = static_cast<float>(total - utuh);
    Memory::Write16(alamat, static_cast<uint16_t>(std::min(kini + utuh, maksimum)));
}

uint32_t CariEntri(uint32_t tim, int32_t plyid) {
    const uint32_t awal = Memory::Read32(kGlobal - 23208u + tim * 4u);
    for (uint32_t i = 0; awal != 0 && i < 16; ++i) {
        const uint32_t e = awal + i * 328u;
        const int32_t id = static_cast<int32_t>(Memory::Read32(e));
        if (id == 0) break;
        if (id == plyid) return e;
    }
    return 0;
}

void IsiSedetik(const Setelan& s) {
    const uint32_t param = Memory::Read32(kGlobal - 23244u);
    if (param == 0) {
        return;
    }
    bool timManusia[2] = {};
    for (uint32_t i = 0; i < 22; ++i) {
        const uint32_t pw = kPemain + i * 256u;
        const uint32_t tim = Memory::Read8(pw + 46u), sisi = Memory::Read8(pw + 128u);
        const int32_t plyid = static_cast<int16_t>(Memory::Read16(pw + 68u));
        if (tim > 1 || sisi > 1 || plyid <= 0 || Memory::Read32(kSisiManusia + sisi * 4u) == 0) {
            continue;
        }
        timManusia[tim] = true;
        if (s.petir <= 0 || Memory::Read8(pw + 144u) != 4 || Memory::Read8(pw + 145u) != 4) {
            continue;
        }
        const uint32_t e = CariEntri(tim, plyid);
        if (e == 0 || (Memory::Read32(e + 280u) & kKunci) != 0) {
            continue;
        }
        const uint32_t idx = Memory::Read32(e + 4u);
        if (idx < 16) {
            Tambah(kPoin + tim * 192u + idx * 12u, static_cast<int32_t>(Memory::Read32(param + 8244u)), s.petir,
                   g_sisaPetir[tim][idx]);
        }
    }
    for (uint32_t tim = 0; tim < 2 && s.tp > 0; ++tim) {
        const uint32_t awal = Memory::Read32(kGlobal - 23208u + tim * 4u);
        for (uint32_t i = 0; timManusia[tim] && awal != 0 && i < 16; ++i) {
            const uint32_t e = awal + i * 328u;
            if (Memory::Read32(e) == 0) break;
            const uint32_t idx = Memory::Read32(e + 4u);
            if (idx >= 16 || (Memory::Read32(e + 280u) & kKunci) != 0) continue;
            const uint32_t baris = kPoin + tim * 192u + idx * 12u;
            Tambah(baris + 2u, static_cast<int16_t>(Memory::Read16(baris + 4u)), s.tp, g_sisaTp[tim][idx]);
        }
    }
    for (uint32_t sisi = 0; sisi < 2 && s.api > 0; ++sisi) {
        if (Memory::Read32(kSisiManusia + sisi * 4u) == 0 || Memory::Read8(kTensiDipakai + sisi) != 0) {
            continue;
        }
        const uint32_t tukar = Memory::Read32(kTukarUi);
        const uint32_t gauge = kTensi + (tukar == 0 || tukar == 2 ? sisi : 1u - sisi) * 8u;
        const float maksimum = static_cast<float>(static_cast<int32_t>(Memory::Read32(param + 8240u)));
        const float isi = std::min(Memory::ReadFloat32(gauge + 4u) + maksimum * static_cast<float>(s.api / 100.0),
                                   maksimum);
        Memory::WriteFloat32(gauge + 4u, isi);
        Memory::Write32(gauge, static_cast<uint32_t>(static_cast<int32_t>(isi)));
    }
}

// ---- Unlock dan uang: ditulis ke data save yang sedang dimuat di memori ----
// Game menyalin data ini ke slot hanya saat menyimpan, jadi tanpa save perubahan hilang saat game ditutup
// atau slot dimuat ulang.

constexpr uint32_t kSave = 0x80526100u;          // g_Savedata_Usr
constexpr uint32_t kUkuranSave = 427328u;        // isi kata kedua bila data sudah dibuat atau dimuat

bool Pasang(uint32_t n) {
    const uint32_t alamat = kSave + 28u + (n >> 5) * 4u, bit = 1u << (n & 31u), kata = Memory::Read32(alamat);
    if ((kata & bit) != 0) {
        return false;
    }
    Memory::Write32(alamat, kata | bit);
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
        PasangJurus(static_cast<int16_t>(Memory::Read16(set + i * 2u)));
    }
    PasangJurus(static_cast<int16_t>(Memory::Read16(kSave + 0x10000u - 21088u + static_cast<uint32_t>(id) * 60u)));
    const uint32_t tabel = Memory::Read32(kGlobal - 17632u);
    const int32_t jumlah = std::min(static_cast<int32_t>(Memory::Read32(kGlobal - 17596u)), 500);
    for (int32_t w = 1; tabel != 0 && w < jumlah; ++w) {
        const uint32_t e = tabel + static_cast<uint32_t>(w) * 140u;
        for (uint32_t i = 0; Memory::Read16(e + 132u) != 0 && i < 10; ++i) {
            const int32_t pemilik = static_cast<int16_t>(Memory::Read16(e + 26u + i * 2u));
            if (pemilik == 0) break;
            if (pemilik == id) {
                PasangJurus(w);
                break;
            }
        }
    }
}

// ChkPlyIDEnableScout: hanya karakter yang memang bisa direkrut (365 dari 411 baris tabel).
bool KarakterSah(uint32_t tabel, uint32_t id) {
    const uint32_t e = tabel + id * 328u;
    const uint32_t dasar = Memory::Read32(e);
    return dasar < 412 && (Memory::Read32(tabel + dasar * 328u + 280u) & 6u) == 0 && Memory::Read16(e + 272u) != 0 &&
           static_cast<int32_t>(Memory::Read32(e + 276u)) >= 0;
}

void IsiSave(const Setelan& s) {
    if (Memory::Read32(kSave + 4u) != kUkuranSave) {
        return;
    }
    if (s.uang >= 0) {
        Memory::Write32(kSave + 476u, static_cast<uint32_t>(s.uang));  // Savedata_SetInazmaPoint
    }
    const uint32_t tabel = Memory::Read32(kGlobal - 23212u);
    for (uint32_t id = 1; s.karakter && tabel != 0 && id < 412; ++id) {
        const uint32_t milik = 103u + 2u * 416u + id;
        if ((Memory::Read32(kSave + 28u + (milik >> 5) * 4u) >> (milik & 31u) & 1u) != 0 || !KarakterSah(tabel, id)) {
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
}

void TiapGambar(CpuContext*) {
    using Jam = std::chrono::steady_clock;
    static Jam::time_point terakhir = Jam::now();
    static Jam::duration terkumpul{};
    const Setelan& s = Cheat();
    const auto kini = Jam::now();
    const auto selang = std::min<Jam::duration>(kini - terakhir, std::chrono::milliseconds(250));
    terakhir = kini;
    if (s.karakter || s.jurus || s.uang >= 0) {
        IsiSave(s);
    }
    if (s.petir <= 0 && s.api <= 0 && s.tp <= 0) {
        return;
    }
    if (Memory::Read32(kAdegan) != 3) {
        terkumpul = {};
        return;
    }
    if (Memory::Read32(kJeda) != 0) {
        return;
    }
    terkumpul += selang;
    if (terkumpul >= std::chrono::seconds(1)) {
        terkumpul -= std::chrono::seconds(1);
        IsiSedetik(s);
    }
}

const bool g_pasangCheat = [] {
    VI_HLE_AddRetraceHook(TiapGambar);
    return true;
}();

}  // namespace
