// Cheat dan resolusi bawaan, diatur di config.toml ([cheat] dan [video] resolution_multiplier).
// Alamat dan rumus dari kode game: MI_calGenkiPoint, MI_addGenkiPoint, MI_addInazmaPoint, MI_calTensionGauge,
// Savedata_ChkPlayerFlag, Savedata_ChkWazaEnableFlag, ChkPlyIDEnableScout.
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

namespace {

struct Setelan {
    double petir = 0, api = 0, tp = 0;  // persen dari maksimum per detik; 0 = mati
    bool karakter = false, jurus = false;
};

constexpr const char* kBagianCheat =
    "\n[cheat]\n"
    "# false = mati. Angka = persen dari nilai maksimum yang terisi tiap 1 detik.\n"
    "# Contoh: regen_tp = 5 artinya TP bertambah 5% dari TP maksimum per detik.\n"
    "regen_lightning_gauge = false\n"
    "regen_fire_gauge = false\n"
    "regen_tp = false\n"
    "# true = aktif, false = mati. Save tidak diubah.\n"
    "unlock_all_character = false\n"
    "unlock_all_hissatsu = false\n";

std::string Rapi(std::string s) {
    const size_t a = s.find_first_not_of(" \t\r\"'"), b = s.find_last_not_of(" \t\r\"'");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

double Persen(const std::string& nilai) {
    const double v = std::strtod(nilai.c_str(), nullptr);  // "false" dan "true" menjadi 0
    return std::isfinite(v) ? std::clamp(v, 0.0, 100.0) : 0.0;
}

// Membaca bagian [cheat]; false bila bagian itu belum ada di file.
bool Baca(Setelan& s) {
    std::ifstream file(RuntimeConfigFile::ResolveConfigPath());
    std::string baris, bagian;
    bool ada = false;
    while (std::getline(file, baris)) {
        baris = Rapi(baris.substr(0, baris.find('#')));
        if (baris.size() > 2 && baris.front() == '[' && baris.back() == ']') {
            bagian = Rapi(baris.substr(1, baris.size() - 2));
            ada = ada || bagian == "cheat";
            continue;
        }
        const size_t sama = baris.find('=');
        if (bagian != "cheat" || sama == std::string::npos) {
            continue;
        }
        const std::string kunci = Rapi(baris.substr(0, sama)), nilai = Rapi(baris.substr(sama + 1));
        if (kunci == "regen_lightning_gauge") s.petir = Persen(nilai);
        else if (kunci == "regen_fire_gauge") s.api = Persen(nilai);
        else if (kunci == "regen_tp") s.tp = Persen(nilai);
        else if (kunci == "unlock_all_character") s.karakter = nilai == "true";
        else if (kunci == "unlock_all_hissatsu") s.jurus = nilai == "true";
    }
    return ada;
}

// Game memanggil ini pertama kali sesudah config.toml dibuat atau dibaca runtime.
const Setelan& Cheat() {
    static const Setelan setelan = [] {
        Setelan s;
        RuntimeConfigFile::Get();
        if (!Baca(s)) {
            // Pertama kali dengan versi ini: resolusi bawaan 2x dan bagian [cheat] ditulis ke config.toml.
            RuntimeConfigFile::Mutable().resolutionMultiplier = 2.0f;
            RuntimeConfigFile::WriteSetting("video", "resolution_multiplier", "2.0");
            std::ofstream(RuntimeConfigFile::ResolveConfigPath(), std::ios::app) << kBagianCheat;
        }
        // Renderer Switch memakai graphics.efb_scale (1 atau 2, 0 = ikut layar).
        auto& config = RuntimeConfigFile::Mutable();
        if (!config.efbScale) {
            config.efbScale = static_cast<int32_t>(std::lround(config.resolutionMultiplier.value_or(2.0f)));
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

void TiapGambar(CpuContext*) {
    using Jam = std::chrono::steady_clock;
    static Jam::time_point terakhir = Jam::now();
    static Jam::duration terkumpul{};
    const Setelan& s = Cheat();
    const auto kini = Jam::now();
    const auto selang = std::min<Jam::duration>(kini - terakhir, std::chrono::milliseconds(250));
    terakhir = kini;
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

// ---- Unlock: jawaban fungsi pemeriksa diganti, isi save tetap ----

uint32_t Bendera(uint32_t n) {
    return Memory::Read32(0x80526100u + 28u + (n >> 5) * 4u) >> (n & 31u) & 1u;
}

// ChkPlyIDEnableScout: hanya karakter yang memang bisa direkrut (365 dari 411 baris tabel).
bool KarakterSah(int32_t id) {
    const uint32_t tabel = Memory::Read32(kGlobal - 23212u);
    if (id <= 0 || id >= 412 || tabel == 0) {
        return false;
    }
    const uint32_t e = tabel + static_cast<uint32_t>(id) * 328u;
    const uint32_t dasar = tabel + Memory::Read32(e) * 328u;
    return (Memory::Read32(dasar + 280u) & 6u) == 0 && Memory::Read16(e + 272u) != 0 &&
           static_cast<int32_t>(Memory::Read32(e + 276u)) >= 0;
}

}  // namespace

// jenis: 0 = muncul di Scout, 1 = sudah dilihat, 2 = dimiliki, 3 dan 4 = tanda "baru".
extern "C" uint32_t Inazuma_ChkPlayerFlag_80042DBC(int32_t id, int32_t jenis) {
    if (jenis >= 0 && jenis <= 2 && Cheat().karakter && KarakterSah(id)) {
        return 1;
    }
    return Bendera(static_cast<uint32_t>(id + jenis * 416 + 103));
}
PPC_NATIVE_OVERRIDE(80042DBC, Inazuma_ChkPlayerFlag_80042DBC, uint32_t, (int32_t id, int32_t jenis), (id, jenis));

extern "C" uint32_t Inazuma_ChkWazaEnableFlag_80042A00(int32_t id) {
    if (id >= 1 && id <= 476 && Cheat().jurus) {
        return 1;
    }
    return Bendera(static_cast<uint32_t>(id + 2116));
}
PPC_NATIVE_OVERRIDE(80042A00, Inazuma_ChkWazaEnableFlag_80042A00, uint32_t, (int32_t id), (id));
