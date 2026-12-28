// Alamat di main.dol Inazuma (game/sys/main.dol + mod Xtreme), dari tabel simbol files/InazumaWii.elf.
#pragma once
#include <stdint.h>

enum : uint32_t {
    // mulai
    kMulai = 0x80004050,            // __start
    kArenaLo = 0x809E1DA0,          // sesudah kode mod; dicetak tools/gabung_mod.py
    kAwalSdk = 0x80286000,          // kode sebelum ini milik game, sesudahnya SDK dan pustaka

    // penjadwal
    kRunQueueBits = 0x8050DC50,
    kPemanggilSaveContext = 0x80290A50,   // alamat kembali OSSaveContext di dalam SelectThread
    kOSWakeupThread = 0x80291790,
    kOSSleepThread = 0x802916A0,
    kReschedule = 0x80290B80,       // __OSReschedule
    kRunQueueHint = 0x8050DC4C,
    kKunciJadwal = 0x8050DC48,      // hitungan OSDisableScheduler
    kKonteks = 0x800000D4,          // OSCurrentContext
    kThreadKini = 0x800000E4,       // OSCurrentThread
    kKonteksIdle = 0x808989B0,      // IdleContext milik SelectThread

    // alarm
    kAlarmQueue = 0x8050DBD0,       // head, tail
    kSystemTime = 0x802919F0,       // __OSGetSystemTime
    kInsertAlarm = 0x80288110,
    kSleepAlarmHandler = 0x80291890,

    // layar
    kRetraceCount = 0x8050DE6C,
    kPreRetrace = 0x8050DE40,
    kPostRetrace = 0x8050DE3C,
    kRetraceQueue = 0x8050DE48,
    kFlushFlag = 0x8050DE68,
    kHitungLayar = 0x80900364,      // wiiwk + 324, dinaikkan callback retrace, dibaca wiiVintWait

    // antrean tidur milik SDK
    kAntreGambar = 0x8050E0A8,      // GXDrawDone
    kAntreDisc = 0x8050DCC8,        // DVDReadPrio
    kMuatSelesai = 0x8032EB6C,      // dvd_callback pemuat data game, hanya mencatat hasil

    // suara
    kAXSiap = 0x8050DF00,
    kAXPB = 0x8050E010,
    kAXJumlahVoice = 0x8050E01C,
    kAXOutNewFrame = 0x802A69C0,
    kAXOutAiCallback = 0x802A6C20,
    kAIDCallback = 0x8050DEF8,
    kVideoFrekuensi = 0x8050E524,   // AudioFrequency milik pemutar video

    // game
    kAdegan = 0x8050C42C,           // 2 = menu, 3 = pertandingan
    kSubAdegan = 0x8050C428,
    kJenisKontroler = 0x8050D340,   // extension_typ per kanal: 0 Wii Remote, 1 Nunchuk, 2 Classic
    kKontrolerTersambung = 0x8050E3F0,
};
