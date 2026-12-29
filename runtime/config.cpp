// Membaca config.ini. Setelan lama (config.toml) dipindahkan, kunci yang sudah tidak ada dibuang, yang belum ada ditambahkan.
#include <stdlib.h>
#include "config.h"
#include "host.h"
#include <algorithm>
#include <cmath>
#include <stdio.h>
#include <vector>

namespace {
struct Kunci { const char *bagian, *nama, *bawaan, *keterangan; };
const Kunci kDaftar[] = {
    {"video", "resolution", "2", "# 1 = asli Wii (paling ringan), 2 = 2x (bawaan), 3 = 3x, 0 = ikut layar (2 handheld, 3 dock)"},
    {"cheat", "regen_lightning_gauge", "false", "# false = mati. Angka = persen dari nilai maksimum yang terisi tiap 1 detik."},
    {"cheat", "regen_fire_gauge", "false", nullptr},
    {"cheat", "regen_tp", "false", nullptr},
    {"cheat", "unlock_all_character", "false", "# true = terbuka. Menjadi permanen setelah game di-save."},
    {"cheat", "unlock_all_hissatsu", "false", nullptr},
    {"cheat", "money", "false", "# Angka = jumlah uang (0 sampai 99999999), tanpa titik atau koma. false = mati."},
    {"cheat", "unlock_all_teams", "false", nullptr},
    {"cheat", "auto_win_minigame", "false", "# true = selalu menang di semua minigame, apa pun hasil permainannya."},
    {"cheat", "unlock_all_item_shop", "false", "# true = semua barang di toko bisa dibeli (uang tetap terpakai). Menjadi permanen setelah game di-save."},
    {"cheat", "max_all_bond", "false", "# true = ikatan semua karakter 100. Menjadi permanen setelah game di-save."},
    {"cheat", "hissatsu_gauge_reduce", "false", "# Angka = gauge yang dibutuhkan tiap level hissatsu, persen dari aslinya (20 = cukup 20%). false = mati."},
    {"log", "profiler", "0", "# 1 = catat fungsi terberat ke log untuk mencari penyebab lambat (memperlambat game), 0 = mati"},
};

std::string rapi(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\"'"), b = s.find_last_not_of(" \t\r\"'");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
double persen(const std::string &v) {   // "false" dan "true" menjadi 0
    const double d = strtod(v.c_str(), nullptr);
    return std::isfinite(d) ? std::clamp(d, 0.0, 100.0) : 0.0;
}
double sisa_gauge(const std::string &v) {   // selain angka berarti mati
    char *akhir = nullptr;
    const double d = strtod(v.c_str(), &akhir);
    return v.empty() || *akhir || !std::isfinite(d) || d < 0 ? -1 : std::min(d, 100.0);
}
int64_t uang(const std::string &v) {    // selain angka bulat berarti mati
    if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos) return -1;
    return v.size() > 12 ? 99999999 : std::min<int64_t>(strtoll(v.c_str(), nullptr, 10), 99999999);
}

Config muat() {
    const std::string path = ina_path("config.ini"), toml = ina_path("config.toml");
    std::vector<std::string> isi;
    FILE *f = fopen(path.c_str(), "r");
    const bool pindah = !f && (f = fopen(toml.c_str(), "r"));
    if (f) {
        char baris[1024];
        while (fgets(baris, sizeof baris, f)) {
            std::string s = baris;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            isi.push_back(s);
        }
        fclose(f);
    }
    // nilai[i] = isi kunci ke-i; akhir[bagian] = baris sesudah judul bagian
    constexpr size_t N = sizeof kDaftar / sizeof *kDaftar;
    std::string nilai[N], bagian, lama;
    bool ada[N] = {};
    size_t barisLama = 0, barisLebar = 0, barisProfil = 0;
    for (size_t i = 0; i < isi.size(); i++) {
        const std::string b = rapi(isi[i].substr(0, isi[i].find('#')));
        if (b.size() > 2 && b.front() == '[' && b.back() == ']') { bagian = rapi(b.substr(1, b.size() - 2)); continue; }
        const size_t eq = b.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = rapi(b.substr(0, eq)), v = rapi(b.substr(eq + 1));
        if (bagian == "video" && k == "resolution_multiplier") { barisLama = i + 1; lama = v; }
        if (bagian == "video" && k == "widescreen") barisLebar = i + 1;
        if (k == "profil") barisProfil = i + 1;     // dulu menyala di semua config.ini
        for (size_t n = 0; n < N; n++)
            if (k == kDaftar[n].nama && bagian == kDaftar[n].bagian) { nilai[n] = v; ada[n] = true; }
    }
    bool ubah = pindah || barisLama || barisLebar || barisProfil;
    auto buang = [&](size_t baris) {        // beserta keterangan di atasnya
        const bool ket = baris >= 2 && (isi[baris - 2].find("16:9") != std::string::npos || isi[baris - 2].find("fungsi terberat") != std::string::npos);
        isi.erase(isi.begin() + baris - 1 - ket, isi.begin() + baris);
        for (size_t *b : {&barisLama, &barisLebar}) if (*b > baris) *b -= 1 + ket;
    };
    if (barisProfil) buang(barisProfil);
    if (barisLebar) buang(barisLebar);
    if (barisLama) {
        if (ada[0]) isi.erase(isi.begin() + barisLama - 1);
        else { isi[barisLama - 1] = "resolution = " + lama; nilai[0] = lama; ada[0] = true; }
    }
    for (size_t n = 0; n < N; n++) {
        if (ada[n]) continue;
        ubah = true;
        nilai[n] = kDaftar[n].bawaan;
        const std::string judul = std::string("[") + kDaftar[n].bagian + "]";
        size_t at = isi.size();
        bool ketemu = false;
        for (size_t i = 0; i < isi.size(); i++) {   // akhir bagian = sebelum judul berikutnya
            const std::string b = rapi(isi[i].substr(0, isi[i].find('#')));
            if (b == judul) { ketemu = true; at = isi.size(); }
            else if (ketemu && !b.empty() && b.front() == '[') { at = i; break; }
        }
        if (!ketemu) {
            if (!isi.empty()) isi.push_back("");
            isi.push_back(judul);
            at = isi.size();
        }
        while (at > 0 && isi[at - 1].empty()) at--;
        if (kDaftar[n].keterangan) isi.insert(isi.begin() + at++, kDaftar[n].keterangan);
        isi.insert(isi.begin() + at, std::string(kDaftar[n].nama) + " = " + nilai[n]);
    }
    if (ubah)
        if (FILE *f = fopen(path.c_str(), "w")) {
            for (const std::string &s : isi) fprintf(f, "%s\n", s.c_str());
            if (!fclose(f) && pindah) remove(toml.c_str());
        }
    Config c;
    c.resolusi = (int)std::lround(std::clamp(strtod(nilai[0].c_str(), nullptr), 0.0, 3.0));
    c.petir = persen(nilai[1]);
    c.api = persen(nilai[2]);
    c.tp = persen(nilai[3]);
    c.karakter = nilai[4] == "true";
    c.jurus = nilai[5] == "true";
    c.uang = uang(nilai[6]);
    c.tim = nilai[7] == "true";
    c.minigame = nilai[8] == "true";
    c.toko = nilai[9] == "true";
    c.ikatan = nilai[10] == "true";
    c.gauge = sisa_gauge(nilai[11]);
    c.profil = nilai[12] == "true" || nilai[12] == "1";
    host_log("[config] resolution=%d petir=%g api=%g tp=%g karakter=%d jurus=%d tim=%d uang=%lld minigame=%d toko=%d ikatan=%d gauge=%g profil=%d", c.resolusi,
             c.petir, c.api, c.tp, c.karakter, c.jurus, c.tim, (long long)c.uang, c.minigame, c.toko, c.ikatan, c.gauge, c.profil);
    return c;
}
}  // namespace

const Config &config() {
    static const Config c = muat();
    return c;
}
