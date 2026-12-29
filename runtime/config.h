// Setelan pemain: config.ini di folder NRO, dibuat otomatis bila belum ada.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string>

#ifdef __SWITCH__
#define INA_DIR "sdmc:/switch/Inazuma-Switch"
#else
#define INA_DIR (getenv("SIM_DIR") ? getenv("SIM_DIR") : ".")
#endif
inline std::string ina_path(const char *nama) { return std::string(INA_DIR) + "/" + nama; }

struct Config {
    int resolusi = 2;               // 0 = ikut layar, 1 = 640x528, 2 = 2x, 3 = 3x
    bool profil = false;
    double petir = 0, api = 0, tp = 0;   // persen dari maksimum per detik; 0 = mati
    bool karakter = false, jurus = false, tim = false, minigame = false, toko = false, ikatan = false;
    double gauge = -1;              // gauge hissatsu yang dibutuhkan, persen dari aslinya; -1 = mati
    int64_t uang = -1;              // -1 = mati
};
const Config &config();             // dibaca sekali
