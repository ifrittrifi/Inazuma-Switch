// Menunggu pekerjaan host (gambar selesai, disc terbaca) seperti di Wii: hanya thread game pemanggil yang tidur, thread
// lain tetap berjalan. Dibangunkan dari vi.inc. Disertakan dari guest.cpp.
namespace {
struct Tunggu { GuestThread *siapa; uint32_t antrean; bool (*selesai)(uint64_t); uint64_t arg; bool bangun; };
std::vector<Tunggu> g_tunggu;
bool g_antar;                       // sedang mengantar callback: tidak boleh tidur
uint64_t g_tidurGambar, g_tidurDisc, g_sela;
}
static void thread_status() {
    host_log("[thread] dibuat=%u dilepas=%u tersisa=%zu tidur_gambar=%llu tidur_disc=%llu disela=%llu", g_threadBaru, g_threadLepas,
             g_threads.size(), (unsigned long long)g_tidurGambar, (unsigned long long)g_tidurDisc, (unsigned long long)g_sela);
}
static bool boleh_tidur(CpuContext *c) {
    auto rd = [](uint32_t a) { return MemoryInline::Read32Slow(a); };
    return !g_antar && (c->msr & 0x8000) && int32_t(rd(kKunciJadwal)) <= 0 && rd(kThreadKini) && rd(kThreadKini) == rd(kKonteks);
}
static void tidur_sampai(CpuContext *c, uint32_t antrean, bool (*selesai)(uint64_t), uint64_t arg) {
    if (selesai(arg)) return;
    GuestThread *me = thread_current();
    g_tunggu.push_back({me, antrean, selesai, arg, false});
    auto punyaku = [me] { return std::find_if(g_tunggu.begin(), g_tunggu.end(), [me](const Tunggu &t) { return t.siapa == me; }); };
    while (!selesai(arg)) {
        punyaku()->bangun = false;
        ios_reply(c, kOSSleepThread, antrean, 0);
    }
    g_tunggu.erase(punyaku());
}
static bool tunggu_bangunkan(CpuContext *c) {
    for (Tunggu &t : g_tunggu) {
        if (t.bangun || !t.selesai(t.arg)) continue;
        const uint32_t antrean = t.antrean;
        for (Tunggu &u : g_tunggu) if (u.antrean == antrean && u.selesai(u.arg)) u.bangun = true;
        ios_reply(c, kOSWakeupThread, antrean, 0);
        return true;
    }
    return false;
}
static bool tunggu_gambar() {
    for (const Tunggu &t : g_tunggu) if (t.antrean == kAntreGambar && !t.bangun) return true;
    return false;
}
static void tunggu_lepas(GuestThread *me) {   // thread dihentikan saat menunggu
    for (size_t i = g_tunggu.size(); i-- > 0;) {
        if (g_tunggu[i].siapa != me) continue;
        while (!g_tunggu[i].selesai(g_tunggu[i].arg)) usleep(200);   // tujuannya masih ditulis thread host
        g_tunggu.erase(g_tunggu.begin() + i);
    }
}

static void gambar_selesai(CpuContext *c) {   // GXDrawDone
    if (!boleh_tidur(c)) { gx_draw_done(); return; }
    const uint64_t t0 = host_us(), sampai = gx_kirim();
    if (!gx_sudah(sampai)) { g_tidurGambar++; tidur_sampai(c, kAntreGambar, [](uint64_t n) { return gx_sudah(n) != 0; }, sampai); }
    g_perf[PERF_GXWAIT] += host_us() - t0;
}

// ---- pembacaan disc di thread host ----
namespace {
struct Baca { const DiscFile *file; uint8_t *ram; uint32_t offset, len; bool selesai; };
pthread_mutex_t g_bacaKunci = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_bacaAda = PTHREAD_COND_INITIALIZER;
std::deque<Baca *> g_baca;
}
static void *baca_thread(void *) {
#ifdef __SWITCH__
    svcSetThreadCoreMask(threadGetCurHandle(), 0, 1);   // hampir selalu menunggu SD
#endif
    static DiscBuka buka;
    for (;;) {
        pthread_mutex_lock(&g_bacaKunci);
        while (g_baca.empty()) pthread_cond_wait(&g_bacaAda, &g_bacaKunci);
        Baca *b = g_baca.front();
        g_baca.pop_front();
        pthread_mutex_unlock(&g_bacaKunci);
        disc_isi(buka, *b->file, b->ram, 0, b->len, b->offset);
        __atomic_store_n(&b->selesai, true, __ATOMIC_RELEASE);
    }
    return nullptr;
}
static uint32_t dvd_read_tidur(CpuContext *c, uint32_t info, uint32_t dst, uint32_t len, uint32_t offset) {
    static bool jalan;
    const DiscFile *e = disc_cari(MemoryInline::Read32Slow(info + 0x30));
    uint8_t *ram = const_cast<uint8_t *>(guest_ptr(dst, len));
    if (!e || !ram || !len || disc_video(*e) || !boleh_tidur(c)) return dvd_read(info, dst, len, offset);
    if (!jalan) {
        pthread_t t;
        if (pthread_create(&t, nullptr, baca_thread, nullptr)) return dvd_read(info, dst, len, offset);
        jalan = true;
    }
    disc_catat(*e, info, dst, len, offset);
    // di heap: bila thread game dihentikan saat menunggu, tumpukannya bisa dipakai ulang
    Baca *b = new Baca{e, ram, offset, len, false};
    pthread_mutex_lock(&g_bacaKunci);
    g_baca.push_back(b);
    pthread_cond_signal(&g_bacaAda);
    pthread_mutex_unlock(&g_bacaKunci);
    g_tidurDisc++;
    tidur_sampai(c, kAntreDisc, [](uint64_t p) { return __atomic_load_n(&reinterpret_cast<Baca *>(p)->selesai, __ATOMIC_ACQUIRE); }, reinterpret_cast<uint64_t>(b));
    delete b;
    return len;
}
// Di Wii, callback pembacaan datang lewat interupsi, belakangan. Di sini selalu sudah selesai saat kembali: game dan NW4R
// memeriksa keadaan DVDCommandBlock atau berputar menunggunya tanpa memberi celah lain. Pemuat data game (termasuk data
// jurus) berjalan di thread sendiri, jadi thread itu saja yang tidur.
static void dvd_read_async(CpuContext *c) {
    const uint32_t info = c->gpr[3], cb = c->gpr[7];
    const uint32_t result = (cb == kMuatSelesai ? dvd_read_tidur(c, info, c->gpr[4], c->gpr[5], c->gpr[6])
                                                : dvd_read(info, c->gpr[4], c->gpr[5], c->gpr[6]));
    ios_reply(c, cb, result, info);
    c->gpr[3] = 1;
}
