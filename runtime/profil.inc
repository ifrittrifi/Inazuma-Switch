// Profil CPU thread guest: tiap 2 ms thread yang sedang berjalan dijeda sebentar dan alamat instruksinya
// dicatat. Tiap 30 detik bagian terpanas ditulis ke log sebagai jarak dari host_log; nama fungsinya
// dicari dari daftar simbol yang dicetak workflow build. Disertakan dari main.cpp.
extern volatile uint32_t g_fiberHandle, g_gxHandle;
#define PROFIL_SLOT 32768   // pangkat dua
struct ProfilSlot { uint64_t kunci; uint32_t n; };
static ProfilSlot g_profil[2][PROFIL_SLOT];   // 0 = thread game, 1 = thread pengurai gambar

static void profil_catat(ProfilSlot *tabel, uint64_t kunci) {
    uint32_t i = (uint32_t)((kunci * 0x9E3779B97F4A7C15ull) >> 40) & (PROFIL_SLOT - 1);
    for (int coba = 0; coba < 64; coba++, i = (i + 1) & (PROFIL_SLOT - 1)) {
        if (!tabel[i].n) tabel[i].kunci = kunci;
        if (tabel[i].kunci == kunci) { tabel[i].n++; return; }
    }
}
static void profil_tulis(ProfilSlot *tabel, const char *nama, uint32_t total) {
    static uint16_t urut[PROFIL_SLOT];
    int ada = 0;
    for (int i = 0; i < PROFIL_SLOT; i++) if (tabel[i].n) urut[ada++] = (uint16_t)i;
    const int ambil = ada < 320 ? ada : 320;
    std::partial_sort(urut, urut + ambil, urut + ada, [tabel](uint16_t a, uint16_t b) { return tabel[a].n > tabel[b].n; });
    uint32_t tercakup = 0;
    for (int i = 0; i < ambil; i++) tercakup += tabel[urut[i]].n;
    host_log("[%s] sampel=%u tercatat_di_bawah=%u", nama, total, tercakup);
    char baris[256];
    int pakai = 0;
    for (int i = 0; i < ambil; i++) {
        // kunci = jarak dari host_log dalam satuan 64 byte
        pakai += snprintf(baris + pakai, sizeof baris - pakai, " %llX:%u",
                          (unsigned long long)tabel[urut[i]].kunci, tabel[urut[i]].n);
        if (i % 12 == 11 || i == ambil - 1) { host_log("[%s]%s", nama, baris); pakai = 0; }
    }
    memset(tabel, 0, sizeof(ProfilSlot) * PROFIL_SLOT);
}
static void profil_thread(void *) {
    static ThreadContext ctx;
    const uint64_t basis = (uint64_t)&host_log;
    uint64_t lapor = host_us() + 30000000;
    uint32_t total[2] = {0, 0}, gagal = 0;
    for (;;) {
        svcSleepThread(2000000);
        const Handle hs[2] = {g_fiberHandle, g_gxHandle};
        for (int k = 0; k < 2; k++) {
            const Handle h = hs[k];
            if (h && R_SUCCEEDED(svcSetThreadActivity(h, ThreadActivity_Paused))) {
                // selama thread dijeda jangan memanggil apa pun yang mengunci (log, malloc)
                const Result rc = svcGetThreadContext3(&ctx, h);
                svcSetThreadActivity(h, ThreadActivity_Runnable);
                if (R_SUCCEEDED(rc)) { profil_catat(g_profil[k], (uint64_t)((int64_t)(ctx.pc.x - basis) >> 6)); total[k]++; }
            } else if (h && ++gagal == 100)
                host_log("[profil] thread tidak bisa dijeda");
        }
        if (host_us() >= lapor) {
            if (total[0]) profil_tulis(g_profil[0], "profil", total[0]);
            if (total[1]) profil_tulis(g_profil[1], "profil-gx", total[1]);
            total[0] = total[1] = 0;
            lapor += 30000000;
        }
    }
}
