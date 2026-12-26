// Sinyal layar (retrace 60 Hz). Tidak ada interupsi, jadi disuntikkan saat penjadwal game menganggur:
// loop idle di SelectThread hanya membaca RunQueueBits berulang-ulang (terdeteksi di memory.cpp).
// Disertakan dari guest.cpp.
#include <unistd.h>

extern "C" void guest_idle_tick(void) {
    static bool busy;
    static int ticks;
    if (busy) return;
    busy = true;
    CpuContext *c = &g_cpu;
    static uint64_t next;
    alarm_tick(c);
    // antar callback NAND dulu; bila jadwal retrace belum tiba, tidak perlu menunggu
    int delivered = 0;
    while (delivered < 8 && nand_deliver(c)) delivered++;
    if (delivered && host_us() < next) { busy = false; return; }
    uint64_t now = host_us();
    // Retrace hanya bisa diantar saat game menunggu. Yang terlambat diantar tanpa tidur dulu (utang maksimal 4).
    static int ax_budget = 12;   // frame suara yang boleh mendahului retrace yang sudah terlambat
    const bool need_audio = ax_ready() && host_audio_level() < 3200;
    if (!next) next = now;
    if (now < next) {
        // suara mengikuti pemutarnya: frame AX dibuat selama cadangan belum 100 ms. Satu panggilan
        // hanya satu frame, agar thread suara yang dibangunkan sempat bekerja sebelum frame berikutnya
        if (need_audio) { suara_frame(c); busy = false; return; }
        const uint64_t until = std::min<uint64_t>(next, now + 2000);
        usleep(until - now);
        g_perf[PERF_WAIT] += until - now;
        if (until != next) { busy = false; return; }
    } else {
        if (need_audio && ax_budget > 0) { ax_budget--; suara_frame(c); busy = false; return; }
        if (now > next + 4 * 16667) next = now - 4 * 16667;
    }
    ax_budget = 12;
    next += 16667;
    gx_flush();   // jangan sampai sisa frame tertahan di penampung
    const uint32_t count = MemoryInline::Read32Slow(kRetraceCount) + 1;
    MemoryInline::Write32Slow(kRetraceCount, count);
    g_retrace++;
    MemoryInline::Write32Slow(kFlushFlag, 0);        // VIFlush: pengaturan layar langsung berlaku
    // catat tiap pergantian adegan
    static uint32_t adegan = ~0u, sub = ~0u;
    if (MemoryInline::Read32Slow(kAdegan) != adegan || MemoryInline::Read32Slow(kSubAdegan) != sub) {
        adegan = MemoryInline::Read32Slow(kAdegan);
        sub = MemoryInline::Read32Slow(kSubAdegan);
        host_log("[adegan] %d/%d pada retrace %llu", (int)adegan, (int)sub, (unsigned long long)g_retrace);
    }
    pad_classic();
    cheat_tick();
#ifndef __SWITCH__   // hanya simulasi: di Switch rincian berkala ini membengkakkan log dan menambah tulisan ke SD
    // tiap 5 detik (maksimal 2 menit): di mana tiap thread menunggu, dan apa yang digambar
    if (g_retrace % 300 == 0 && g_retrace <= 7200) {
        thread_report(c->gpr[1]);
        g_dump_draws = 4;
    }
#endif
    ios_reply(c, MemoryInline::Read32Slow(kPreRetrace), count, 0);   // callback pre-retrace
    ios_reply(c, MemoryInline::Read32Slow(kPostRetrace), count, 0);   // callback post-retrace
    ios_reply(c, kOSWakeupThread, kRetraceQueue, 0);                       // OSWakeupThread(antrean VI)
    if (MemoryInline::Read32Slow(kRunQueueBits)) ticks = 0;
    else if (++ticks == 600) host_log("[vi] semua thread menunggu sesuatu selain layar");
    busy = false;
}
