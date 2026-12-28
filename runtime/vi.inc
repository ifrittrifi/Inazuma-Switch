// Sinyal layar (retrace 60 Hz). Tidak ada interupsi, jadi disuntikkan saat penjadwal game menganggur:
// loop idle di SelectThread hanya membaca RunQueueBits berulang-ulang (terdeteksi di memory.cpp).
// Disertakan dari guest.cpp.
#include <unistd.h>

// `menganggur`: dipanggil dari loop idle penjadwal, boleh tidur. Selain itu dari sela() di tengah thread yang bekerja.
static uint64_t g_retraceBerikut;
static bool g_putarLayar;   // thread yang berjalan menunggu layar dengan berputar (wiiVintWait), tidak lewat antrean VI
static void antar(CpuContext *c, bool menganggur) {
    static int ticks;
    if (g_antar) return;
    g_antar = true;
    bool &busy = g_antar;
    uint64_t &next = g_retraceBerikut;
    alarm_tick(c);
    if (tunggu_bangunkan(c)) { busy = false; return; }
    // Selama game menunggu gambar selesai (GXDrawDone), retrace ditahan sebagai utang supaya laju game tidak
    // terkunci ke kelipatan 60 Hz; thread lain, alarm, dan suara tetap berjalan.
    const bool tahan = tunggu_gambar();
    // antar callback NAND dulu; bila jadwal retrace belum tiba, tidak perlu menunggu
    int delivered = 0;
    while (delivered < 8 && nand_deliver(c)) delivered++;
    uint64_t now = host_us();
    if ((delivered || MemoryInline::Read32Slow(kRunQueueBits)) && now < next) { busy = false; return; }
    // Retrace hanya bisa diantar saat game menunggu. Yang terlambat diantar tanpa tidur dulu (utang maksimal 4).
    static int ax_budget = 12;   // frame suara yang boleh mendahului retrace yang sudah terlambat
    const bool need_audio = ax_ready() && !ai_video() && host_audio_level() < 3200;
    if (!next) next = now;
    if (!menganggur) {
        if (need_audio) suara_frame(c);
        // hanya bila ada yang menunggu layar; kalau tidak, dibiarkan sebagai utang seperti biasa
        if (now < next || tahan || !(g_putarLayar || MemoryInline::Read32Slow(kRetraceQueue))) { busy = false; return; }
    } else if (tahan) {
        if (need_audio) { suara_frame(c); busy = false; return; }
        usleep(100);
        busy = false;
        return;
    }
    if (now < next) {
        // suara mengikuti pemutarnya: frame AX dibuat selama cadangan belum 100 ms. Satu panggilan
        // hanya satu frame, agar thread suara yang dibangunkan sempat bekerja sebelum frame berikutnya
        if (need_audio) { suara_frame(c); busy = false; return; }
        const uint64_t until = std::min<uint64_t>(next, now + (g_tunggu.empty() ? 500 : 100));   // alarm game (jeda antarframe video) diperiksa tiap 0,5 ms
        usleep(until - now);
        g_perf[PERF_WAIT] += until - now;
        if (until != next) { busy = false; return; }
    } else {
        if (menganggur && need_audio && ax_budget > 0) { ax_budget--; suara_frame(c); busy = false; return; }
        if (now > next + 4 * 16667) next = now - 4 * 16667;
    }
    ax_budget = 12;
    next += 16667;
    gx_flush();   // jangan sampai sisa frame tertahan di penampung
    const uint32_t count = MemoryInline::Read32Slow(kRetraceCount) + 1;
    MemoryInline::Write32Slow(kRetraceCount, count);
    g_retrace++;
    MemoryInline::Write32Slow(kFlushFlag, 0);        // VIFlush: pengaturan layar langsung berlaku
    video_suara(c);
    pad_classic();
    cheat_tick();
#ifndef __SWITCH__   // hanya simulasi: di Switch rincian berkala ini membengkakkan log dan menambah tulisan ke SD
    // tiap 5 detik (maksimal 2 menit): di mana tiap thread menunggu
    if (g_retrace % 300 == 0 && g_retrace <= 7200) thread_report(c->gpr[1]);
#endif
    ios_reply(c, MemoryInline::Read32Slow(kPreRetrace), count, 0);   // callback pre-retrace
    ios_reply(c, MemoryInline::Read32Slow(kPostRetrace), count, 0);   // callback post-retrace
    ios_reply(c, kOSWakeupThread, kRetraceQueue, 0);                       // OSWakeupThread(antrean VI)
    if (MemoryInline::Read32Slow(kRunQueueBits)) ticks = 0;
    else if (++ticks == 600) host_log("[vi] semua thread menunggu sesuatu selain layar");
    busy = false;
}
extern "C" void guest_idle_tick(void) { antar(&g_cpu, true); }

// Pengganti interupsi di tengah pekerjaan panjang (membongkar data jurus): thread yang lebih penting dibangunkan dan
// langsung berjalan, seperti di Wii. Dipanggil hanya dari hook, saat interupsi dan penjadwal game aktif.
static void sela(CpuContext *c) {
    if (!boleh_tidur(c)) return;
    static uint64_t terakhir;
    const uint64_t kini = host_us();
    if (kini < terakhir + 200) return;
    terakhir = kini;
    const uint32_t konteks = MemoryInline::Read32Slow(kKonteks);
    MemoryInline::Write32Slow(kKonteks, kKonteksIdle);   // SelectThread tidak berpindah selama callback, seperti di dalam interupsi
    antar(c, false);
    MemoryInline::Write32Slow(kKonteks, konteks);
    if (MemoryInline::Read32Slow(kRunQueueHint)) { g_sela++; ios_reply(c, kReschedule, 0, 0); }
}

// wiiVintWait(n): di Wii berputar membaca hitungan layar yang dinaikkan interupsi. Dipakai saat suara harus siap dulu
// sebelum lanjut (shdVceLoad); thread suara dan pembaca disc berjalan di sela-selanya.
static void tunggu_layar(CpuContext *c) {
    int32_t n = std::max<int32_t>(int32_t(c->gpr[3]), 1);
    for (uint32_t lama = MemoryInline::Read32Slow(kHitungLayar); n > 0;) {
        if (!boleh_tidur(c)) { host_log("[vi] wiiVintWait dilewati: interupsi mati"); return; }
        g_putarLayar = true;
        sela(c);
        g_putarLayar = false;
        const uint32_t kini = MemoryInline::Read32Slow(kHitungLayar);
        if (kini == lama) { usleep(200); continue; }
        lama = kini;
        n--;
    }
}
