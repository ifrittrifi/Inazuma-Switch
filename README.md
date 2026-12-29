# Inazuma-Switch

Port Inazuma Eleven GO Strikers 2013 Xtreme (Wii, `S5SJHX`, ENG 2.0) ke Nintendo Switch lewat rekompilasi statis.
Susunan repo, runtime, dan cara build mengikuti [Rune-Frontier](https://github.com/ifrittrifi/Rune-Frontier).
**Repo ini harus tetap private: berisi kode game.**

## Kartu SD

```
sdmc:/switch/Inazuma-Switch/
├── Inazuma-Switch.nro
├── game/            (hasil ekstrak disc, isinya jangan diubah)
│   ├── sys/
│   └── files/
├── config.ini       (dibuat otomatis)
├── save/            (dibuat otomatis)
└── shaders/         (dibuat otomatis: shader yang pernah dipakai, supaya sesi berikutnya tidak tersendat)
```

Buka hbmenu lewat title takeover (tahan R saat membuka game), bukan dari Album. Tahan + dan - selama 1 detik untuk keluar.
Bila ada masalah, kirim `Inazuma-Switch.log`.

Kontrol: gamepad Switch dibaca game sebagai Classic Controller (A, B, X, Y, L, R, ZL, ZR, +, -, D-pad, dua stik).

## config.ini

| Kunci | Isi |
|---|---|
| `[video] resolution` | `2` = 2x (bawaan), `1` = asli Wii, `3` = 3x, `0` = ikut layar (2 handheld, 3 dock) |
| `[cheat] regen_lightning_gauge`, `regen_fire_gauge`, `regen_tp` | angka = persen dari maksimum per detik, `false` = mati |
| `[cheat] hissatsu_gauge_reduce` | angka 0 sampai 100 = gauge yang dibutuhkan untuk tiap level hissatsu tembakan, persen dari aslinya (`20` = cukup 20%, `100` = normal), `false` = mati; hanya tim yang dimainkan manusia |
| `[cheat] unlock_all_character`, `unlock_all_hissatsu`, `unlock_all_teams` | `true` / `false`; permanen hanya bila game di-save. `unlock_all_hissatsu` juga membuka Mixi Max |
| `[cheat] unlock_all_item_shop` | `true` = semua barang di toko bisa dibeli (uang tetap terpakai), `false` = mati; permanen hanya bila game di-save |
| `[cheat] max_all_bond` | `true` = ikatan semua karakter 100, `false` = mati; permanen hanya bila game di-save |
| `[cheat] money` | angka 0 sampai 99999999 (ditahan di angka itu), `false` = mati |
| `[cheat] auto_win_minigame` | `true` = selalu menang di semua minigame (nilai Platinum, dan mengalahkan semua lawan COM), `false` = mati |
| `[log] profiler` | `0` = mati (bawaan), `1` = catat fungsi terberat ke log; memperlambat game, hanya untuk mencari penyebab lambat |

## Workflow (semua manual)

| Nama | Guna |
|---|---|
| `full-build` | bangun NRO dari nol, simpan cache objek |
| `no-cache-build` | bangun NRO, hanya yang berubah |
| `translate` | terjemahkan kode saja, untuk memeriksa |
| `simulasi` | jalankan game di server dengan data cabang `uji-data`; hasil `potret` ada di log |

## Isi repo

| Berkas | Isi |
|---|---|
| `game/` | `main.dol`, `InazumaWii.elf`, `CustomCode.bin`: bahan rekompilasi |
| `inazuma.yml` | proyek penerjemah [WiiCompiled](https://github.com/patchzyy/Wiicompiled) (dipin di workflow) |
| `tools/gabung_mod.py` | menyatukan mod Xtreme ke `main.dol`, membuat peta fungsi |
| `tools/pecah.py` | menyiapkan hasil terjemahan: fungsi dikumpulkan per berkas besar agar saling memanggil langsung |
| `runtime/hooks.inc`, `alamat.h` | fungsi SDK yang diganti dan alamatnya |
| `runtime/fiber.cpp` | tumpukan tiap thread game dan perpindahannya |
| `runtime/*.inc` | thread, menunggu gambar/disc, alarm, layar, suara (AX), disc, IOS, NAND, kontroler, cheat |
| `runtime/gx*` | pengurai perintah GX: vertex, tekstur, register |
| `runtime/gpu.cpp`, `shader_gx.cpp`, `runtime/shader/` | perender Vulkan (NVK dari [MesaBO2-Switch](https://github.com/ifrittrifi/MesaBO2-Switch)); `shader_gx.cpp` membuat shader sesuai register game; `tools/gen_shaders.py` membuat `shaders.h` |
| `sim/` | simulasi PC dan uji perender (`gputest.cpp`) |

`main.dol` gabungan ikut di dalam NRO (romfs); berkas lain dibaca dari `game/` di kartu SD.
