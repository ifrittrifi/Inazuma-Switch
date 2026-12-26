# Inazuma-Switch

Port Inazuma Eleven GO Strikers 2013 Xtreme (Wii, `S5SJHX`, ENG 2.0) ke Nintendo Switch lewat rekompilasi statis.
**Repo ini harus tetap private: berisi kode game.**

Status: kode game dan mod berhasil diterjemahkan (16.128 fungsi). NRO berhasil dibangun; di simulasi masuk pertandingan Exhibition (menu utama dilewati).

Kontrol: gamepad Switch dibaca game sebagai Classic Controller (A, B, X, Y, L, R, ZL, ZR, +, -, D-pad, dua stik).

Setelan di `sdmc:/switch/Inazuma-Switch/config.toml` (dibaca saat game dibuka):

- `[video] resolution`: `2` = 1280x960 (bawaan), `1` = 640x480, `0` = ikut layar (1280x720 handheld, 1920x1080 dock).
- `[cheat] regen_lightning_gauge`, `regen_fire_gauge`, `regen_tp`: angka = persen dari maksimum per detik, `false` = mati. Hanya untuk tim yang dimainkan manusia.
- `[cheat] unlock_all_character`, `unlock_all_hissatsu`: `true` / `false`. Ikut tersimpan saat game di-save; tanpa save tidak tersimpan.
- `[cheat] money`: angka = jumlah uang (0 sampai 99999999), selalu ditahan di angka itu; `false` = mati. Tersimpan hanya bila game di-save.

## Workflow (semua manual)

| Nama | Guna |
|---|---|
| `translate` | terjemahkan kode saja, untuk memeriksa |
| `full-build` | bangun NRO dari nol |
| `no-cache-build` | bangun NRO, hanya yang berubah |
| `simulasi` | jalankan hasil build di server (tanpa gambar); perlu cabang `uji-data` (isi `ambil_uji.sh` dan `ambil_uji_2.sh`) |

## Kartu SD

```
sdmc:/switch/Inazuma-Switch/
├── Inazuma-Switch.nro
├── system/          (dari artifact build)
└── game/            (sys/ dan files/ hasil ekstrak WBFS)
```

## Fakta game

- SDK RVL 23 Agu 2010, NW4R 22 Des 2009, video Mobiclip (`.mo`), IOS56. Versi SDK sama dengan basara-3-nx.
- `files/InazumaWii.elf` di disc masih punya tabel simbol: 13.691 fungsi bernama.
- `main.dol` ENG berbeda dari ELF: 21 kata kode, loader Kamek, dan dua gua kode di `.rodata` (`804B1F50`, `804B20B0`).
- `CustomCode.bin` (Kamek v2) disatukan sebelum penerjemahan oleh `tools/gabung_mod.py`, di `809D7DC0`; arena MEM1 dimulai di `809E1DA0`.

## Asal

- Toolkit: [nx-mod/libdol-nx](https://github.com/nx-mod/libdol-nx), libwii-nx.
- `patches/uam.patch`: [nx-mod/haloce-nx](https://github.com/nx-mod/haloce-nx).
- `patches/libdol-nx`, `patches/libwii-nx`, `sim/pcrun.cpp`, `tools/build-uam.sh` dan pola `port/native/`: [aryajf/basara-3-nx](https://github.com/aryajf/basara-3-nx) (GPL-3.0-or-later).
- Metode simulasi dan workflow: ifrittrifi/Rune-Frontier.
