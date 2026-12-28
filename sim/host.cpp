// Simulasi di PC (x86-64): pengganti runtime/main.cpp milik Switch.
// Pakai: sim <main.dol> <detik> <fst.bin> <folder files> [skrip tombol]. Config dan save di SIM_DIR.
//
// Skrip, satu perintah per baris:
//   wait MS | press TOMBOL MS | potret NAMA.ppm | poke ALAMAT KATA | quit
//   until H L DETIK TOMBOL     tekan berulang sampai adegan H/L (L -1: apa saja; TOMBOL -: tanpa tombol)
//   tugas FUNGSI DETIK TOMBOL  tekan berulang sampai layar menu menjalankan fungsi itu
//   layar MS                  layar mengambil gambar baru paling cepat tiap MS (meniru vsync/GPU yang lambat)
//   belok H L H2 L2 [ALAMAT KATA]  begitu game meminta adegan H/L, ganti tujuannya
#include "alamat.h"
#include "config.h"
#include "gx_frame.h"
#include "host.h"
#include "layar.h"
#include "gpu.h"
#include <execinfo.h>
#include <initializer_list>
#include <map>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <algorithm>
#include <dlfcn.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

static pthread_mutex_t g_logLock = PTHREAD_MUTEX_INITIALIZER;
extern "C" void host_log(const char *fmt, ...) {
    pthread_mutex_lock(&g_logLock);
    static const uint64_t awal = host_us();
    printf("%7.2f ", double(host_us() - awal) / 1e6);
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    putchar('\n'); fflush(stdout);
    pthread_mutex_unlock(&g_logLock);
}
static void stack_dump(const char *why) {
    void *f[24];
    int n = backtrace(f, 24);
    printf("----- %s: tumpukan panggilan\n", why); fflush(stdout);
    backtrace_symbols_fd(f, n, STDOUT_FILENO);
}
void sim_tumpukan(const char *s) { stack_dump(s); }
extern "C" void host_guest_halt(void) { stack_dump("berhenti"); _exit(0); }

// ---- suara: pemutar tiruan menghabiskan 32000 sampel per detik; mentahannya ke SIM_SUARA ----
static uint64_t g_audioIn, g_audioStart, g_audioNyaring;
extern "C" void host_audio(const int16_t *lr, int frames) {
    static FILE *f = getenv("SIM_SUARA") ? fopen(getenv("SIM_SUARA"), "wb") : nullptr;
    if (f) fwrite(lr, 4, frames, f);
    for (int i = 0; i < frames * 2; i++) if (lr[i] > 300 || lr[i] < -300) { g_audioNyaring++; break; }
    if (!g_audioStart) g_audioStart = host_us();
    g_audioIn += frames;
}
extern "C" int host_audio_level(void) {
    if (!g_audioStart) return 0;
    const int64_t left = (int64_t)g_audioIn - (int64_t)((host_us() - g_audioStart) / 21333 * 683);   // audout Switch: 1024 sampel 48 kHz sekaligus
    if (left < 0) { g_audioStart = host_us(); g_audioIn = 0; return 0; }
    return (int)left;
}

// ---- data uji yang tidak lengkap: berkas arsip yang kosong diganti berkas sejenis (tools/susun_uji.py) ----
struct Ganti { uint64_t size, from, fromSize; bool kosong; };
static std::map<std::string, std::map<uint64_t, Ganti>> g_ganti;
static void muat_ganti(const std::string &files) {
    FILE *h = fopen((files + "/../ganti.txt").c_str(), "r");
    if (!h) return;
    char name[128]; long long o, z, a, n; int i, j;
    while (fscanf(h, "%127s %lld %lld %lld %lld %d %d", name, &o, &z, &a, &n, &i, &j) == 7)
        g_ganti[std::string("/") + name][o] = {uint64_t(z), uint64_t(a < 0 ? 0 : a), uint64_t(n), a < 0};
    fclose(h);
}
void sim_ganti(const char *path, FILE *f, uint64_t at, uint8_t *buf, uint32_t size) {   // dari thread guest dan thread pembaca disc
    static pthread_mutex_t kunci = PTHREAD_MUTEX_INITIALIZER;
    struct Kunci { Kunci() { pthread_mutex_lock(&kunci); } ~Kunci() { pthread_mutex_unlock(&kunci); } } jaga;
    const auto t = g_ganti.find(path);
    if (t == g_ganti.end() || !f) return;
    auto e = t->second.upper_bound(at);
    if (e != t->second.begin()) --e;
    for (; e != t->second.end() && e->first < at + size; ++e) {
        const Ganti &g = e->second;
        const uint64_t o = e->first;
        if (o + g.size <= at) continue;
        if (g.kosong) {   // paket kosong: hanya penanda akhir
            static const uint8_t akhir[4] = {0xFF, 0x7F, 0, 0};
            for (uint64_t k = 0; k < 4; k++) if (o + k >= at && o + k < at + size) buf[o + k - at] = akhir[k];
        } else {
            static std::map<std::string, bool> sudah;
            const std::string k = std::string(path) + "@" + std::to_string(o);
            if (sudah.emplace(k, true).second) host_log("[ganti] %s (%llu byte)", k.c_str(), (unsigned long long)g.size);
            const uint64_t b = std::max(o, at), z = std::min(o + g.fromSize, at + size);
            if (b < z) (void)!pread(fileno(f), buf + (b - at), z - b, off_t(g.from + (b - o)));
        }
    }
}

// ---- skrip tombol ----
static volatile uint32_t g_tombol, g_jedaLayar;
static pthread_mutex_t g_potretLock = PTHREAD_MUTEX_INITIALIZER;
static std::string g_potret;        // nama berkas yang diminta
static volatile sig_atomic_t g_done;
extern "C" void host_pad_get(HostPad *out) { *out = HostPad{}; out->buttons = g_tombol; }

static uint32_t word(uint32_t a) {
    const uint8_t *p = guest_ptr(a, 4);
    return p && a >= 0x80000000u ? uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3] : 0;
}
static void poke(uint32_t a, uint32_t v) {
    uint8_t *p = const_cast<uint8_t *>(guest_ptr(a, 4));
    if (p) for (int i = 0; i < 4; i++) p[i] = uint8_t(v >> (24 - 8 * i));
}
struct Belok { long h, l, h2, l2, at, kata; };
static Belok g_belok[8];
static volatile int g_nbelok;
void sim_adegan(uint32_t &h, uint32_t &l) {
    host_log("[skrip] minta adegan %d/%d, stadion %u peta %u", int(h), int(l), word(0x807B1978), word(0x807B197C));
    for (int i = 0; i < g_nbelok; i++) {
        const Belok &b = g_belok[i];
        if (b.h != int(h) || b.l != int(l)) continue;
        if (b.at) poke(uint32_t(b.at), uint32_t(b.kata));
        host_log("[skrip] belok %d/%d -> %ld/%ld", int(h), int(l), b.h2, b.l2);
        h = uint32_t(b.h2); l = uint32_t(b.l2);
        return;
    }
}
static uint32_t tugas_menu() {      // fungsi yang sedang dijalankan tugas teratas menu
    const uint32_t kerja = word(0x8050DA28), t = kerja ? word(kerja) : 0, n = t ? word(t + 12) : 0, max = t ? word(t + 16) : 0;
    return t && n < max && max < 64 ? word(word(t) + n * 12) : 0;
}
static uint32_t tombol(const char *s) {
    static const struct { const char *n; uint32_t b; } T[] = {{"UP", 1}, {"LEFT", 2}, {"ZR", 4}, {"X", 8}, {"A", 0x10}, {"Y", 0x20}, {"B", 0x40},
        {"ZL", 0x80}, {"R", 0x200}, {"PLUS", 0x400}, {"MINUS", 0x1000}, {"L", 0x2000}, {"DOWN", 0x4000}, {"RIGHT", 0x8000}};
    for (const auto &t : T) if (!strcmp(t.n, s)) return t.b;
    return 0;
}
static void ms(long n) { usleep(useconds_t(n) * 1000); }
static void ketuk(const char *w, long lama, long jeda) { g_tombol = tombol(w); ms(lama); g_tombol = 0; ms(jeda); }
extern volatile bool g_tanpaJurus;   // sim/uji.inc
static void *skrip_thread(void *path) {
    FILE *f = fopen(static_cast<const char *>(path), "r");
    char b[256], w[100];
    while (f && fgets(b, sizeof b, f)) {
        long a = 0, c = 0, d = 0;
        Belok x{};
        if (sscanf(b, " press %99s %ld", w, &a) == 2) ketuk(w, a, 60);
        else if (sscanf(b, " wait %ld", &a) == 1) ms(a);
        else if (sscanf(b, " layar %ld", &a) == 1) g_jedaLayar = uint32_t(a);
        else if (strstr(b, "tanpajurus")) g_tanpaJurus = true;
        else if (sscanf(b, " tahan %lx %lx %ld", &a, &c, &d) == 3)     // tulis kata berulang selama d ms
            for (const uint64_t habis = host_us() + uint64_t(d) * 1000; host_us() < habis; ms(5)) poke(uint32_t(a), uint32_t(c));
        else if (sscanf(b, " until %ld %ld %ld %99s", &a, &c, &d, w) == 4) {
            const time_t habis = time(nullptr) + d;
            auto sampai = [&] { return int(word(kAdegan)) == a && (c < 0 || int(word(kSubAdegan)) == c); };
            while (!sampai() && time(nullptr) < habis) ketuk(w, 150, 700);
            host_log("[skrip] until %ld/%ld: %s", a, c, sampai() ? "SAMPAI" : "WAKTU HABIS");
        } else if (sscanf(b, " tugas %lx %ld %99s", &a, &c, w) == 3) {
            const time_t habis = time(nullptr) + c;
            while (tugas_menu() != uint32_t(a) && time(nullptr) < habis) ketuk(w, 150, 1200);
            host_log("[skrip] tugas %lx: %s", a, tugas_menu() == uint32_t(a) ? "SAMPAI" : "WAKTU HABIS");
        } else if (sscanf(b, " tunggu %lx %lx %ld %99s", &a, &c, &d, w) == 4) {   // tekan tombol sampai kata di alamat a = c
            const time_t habis = time(nullptr) + d;
            while (word(uint32_t(a)) != uint32_t(c) && time(nullptr) < habis) { if (char *g = strchr(w, '/')) { *g = 0; ketuk(w, 150, 1200); *g = '/'; if (word(uint32_t(a)) != uint32_t(c)) ketuk(g + 1, 150, 1200); }   // dua tombol bergantian
                else if (tombol(w)) ketuk(w, 150, 700); else ms(100); }
            host_log("[skrip] tunggu %lx: %lx (diminta %lx)", a, long(word(uint32_t(a))), c);
        } else if (sscanf(b, " belok %ld %ld %ld %ld %lx %lx", &x.h, &x.l, &x.h2, &x.l2, &x.at, &x.kata) >= 4) {
            if (g_nbelok < 8) { g_belok[g_nbelok] = x; g_nbelok = g_nbelok + 1; }
        } else if (sscanf(b, " poke %lx %lx", &a, &c) == 2) poke(uint32_t(a), uint32_t(c));
        else if (sscanf(b, " potret %99s", w) == 1) {
            pthread_mutex_lock(&g_potretLock); g_potret = w; pthread_mutex_unlock(&g_potretLock);
            for (int i = 0; i < 600; i++) {
                ms(50);
                pthread_mutex_lock(&g_potretLock); const bool beres = g_potret.empty(); pthread_mutex_unlock(&g_potretLock);
                if (beres) break;
            }
        } else if (strstr(b, "quit")) { g_done = 1; break; }
    }
    if (f) fclose(f);
    return nullptr;
}

extern pthread_t g_fiberRunning;
// ---- profil: tiap 1 ms alamat instruksi thread guest dicatat; tiap 10 detik fungsi terberat ditulis ----
static uint64_t g_sampel[16384], g_pemanggil[16384];
static volatile uint32_t g_nsampel;
static void on_profil(int, siginfo_t *, void *u) {
    const uint32_t n = g_nsampel;
    const auto &r = static_cast<ucontext_t *>(u)->uc_mcontext.gregs;
    if (n < 16384) { g_sampel[n] = uint64_t(r[REG_RIP]); g_pemanggil[n] = *reinterpret_cast<uint64_t *>(r[REG_RSP]); g_nsampel = n + 1; }
}
static void *profil_thread(void *) {
    for (;;) {
        for (int i = 0; i < 10000; i++) { usleep(1000); if (g_fiberRunning) pthread_kill(g_fiberRunning, SIGUSR2); }
        const uint32_t n = g_nsampel;
        std::map<std::string, uint32_t> hitung;
        for (uint32_t i = 0; i < n; i++) {
            Dl_info d{};
            std::string s = dladdr(reinterpret_cast<void *>(g_sampel[i]), &d) && d.dli_sname ? d.dli_sname : "?";
            if (s == "?") {   // memcpy dan sejenisnya di libc: sebut pemanggilnya
                Dl_info e{};
                char k[24]; snprintf(k, sizeof k, "+%llX", (unsigned long long)(g_sampel[i] - uint64_t(d.dli_fbase)));
                s = (dladdr(reinterpret_cast<void *>(g_pemanggil[i]), &e) && e.dli_sname ? std::string("libc<") + e.dli_sname : std::string("libc") + k);
            }
            hitung[s]++;
        }
        g_nsampel = 0;
        std::vector<std::pair<uint32_t, std::string>> urut;
        for (auto &h : hitung) urut.push_back({h.second, h.first});
        std::sort(urut.rbegin(), urut.rend());
        std::string s;
        for (size_t i = 0; i < urut.size() && i < 24; i++) s += " " + urut[i].second.substr(0, 60) + ":" + std::to_string(urut[i].first);
        host_log("[profil] adegan %u/%u sampel=%u%s", word(kAdegan), word(kSubAdegan), n, s.c_str());
    }
    return nullptr;
}
static void on_crash(int sig) {
    signal(sig, SIG_DFL);
    printf("[crash] sinyal %d\n", sig);
    stack_dump("crash");
    guest_status();
    _exit(0);
}
static void on_sample(int) { stack_dump("posisi sekarang"); }
static void *guest_thread(void *) {
    static char alt[1 << 17];
    stack_t ss{}; ss.ss_sp = alt; ss.ss_size = sizeof alt; sigaltstack(&ss, nullptr);
    guest_run();
    g_done = 1;
    return nullptr;
}

int main(int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "pakai: sim <main.dol> <detik> <fst.bin> <folder files> [skrip]\n"); return 2; }
    const int seconds = atoi(argv[2]);
    void *warm[1]; backtrace(warm, 1);   // muat libgcc sebelum dipakai di signal handler
    struct sigaction sa{};
    sa.sa_handler = on_crash; sa.sa_flags = SA_ONSTACK;
    for (int s : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) sigaction(s, &sa, nullptr);
    sa.sa_handler = on_sample; sa.sa_flags = SA_ONSTACK | SA_RESTART;
    sigaction(SIGUSR1, &sa, nullptr);
    gx_reset();
    config();
    muat_ganti(argv[4]);
    if (guest_load_dol(argv[1]) != 0 || guest_load_fst(argv[3], argv[4]) != 0) return 1;
    const bool gambar = layar_init(getenv("SIM_SKALA") ? atoi(getenv("SIM_SKALA")) : 1);
    if (getenv("SIM_PROFIL")) {
        struct sigaction p{};
        p.sa_sigaction = on_profil; p.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
        sigaction(SIGUSR2, &p, nullptr);
        pthread_t q; pthread_create(&q, nullptr, profil_thread, nullptr);
    }
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 256u << 20);
    pthread_t t, s;
    if (pthread_create(&t, &at, guest_thread, nullptr)) { perror("thread"); return 1; }
    if (argc > 5) pthread_create(&s, nullptr, skrip_thread, argv[5]);
    {   // kecepatan mesin uji, agar angka profil antarjalan bisa dibandingkan
        const uint64_t t0 = host_us();
        volatile uint32_t v = 1;
        for (int i = 0; i < 50000000; i++) v = v * 1664525u + 1013904223u;
        host_log("[mesin] %llu ms", (unsigned long long)((host_us() - t0) / 1000));
    }
    const uint64_t mulai = host_us();
    uint64_t lapor = mulai + 10000000;
    uint32_t frame = 0, dilukis = 0, sisa = 0;
    GxFrame fr;
    while (!g_done && host_us() - mulai < uint64_t(seconds) * 1000000) {
        if (host_us() >= lapor) {
            host_log("[sim] frame=%u dilukis=%u suara_nyaring=%llu", frame, dilukis, (unsigned long long)g_audioNyaring);
            guest_status();
            pthread_kill(g_fiberRunning ? g_fiberRunning : t, SIGUSR1);
            lapor += 10000000;
            static uint32_t diam;
            const uint32_t retrace = word(kRetraceCount);
            static uint32_t lalu;
            diam = retrace == lalu ? diam + 1 : 0;
            lalu = retrace;
            if (diam >= 3) { host_log("[sim] macet, dihentikan"); usleep(300000); break; }
        }
        static uint64_t ambilLagi;
        if (host_us() < ambilLagi || !gx_take_frame(fr)) { usleep(1000); continue; }
        ambilLagi = host_us() + g_jedaLayar * 1000;
        frame++;
        if (gambar) { gpu_catat_shader(fr); if (frame % 300 == 0) gpu_simpan_shader(); }
        pthread_mutex_lock(&g_potretLock); const std::string nama = g_potret; pthread_mutex_unlock(&g_potretLock);
        // hanya melukis menjelang potret: 12 frame dulu agar salinan EFB terisi
        if (nama.empty()) { sisa = 0; if (!getenv("SIM_LUKIS")) continue; }
        else if (!sisa) sisa = 13;
        const bool ambil = !nama.empty() && --sisa == 0;
        dilukis++;
        const bool ok = gambar && layar_gambar(&fr, ambil ? ina_path(nama.c_str()).c_str() : nullptr);
        if (ambil) {
            size_t n = 0;
            for (const GxPerintah &p : fr.perintah) n += p.jenis == GX_GAMBAR;
            host_log("[potret] %s %s: %zu gambar, %zu vertex byte, %zu register byte, %zu pipeline", nama.c_str(), ok ? "ok" : "GAGAL", n, fr.vertex.size(), fr.reg.size(), fr.pipa.size());
            pthread_mutex_lock(&g_potretLock); g_potret.clear(); pthread_mutex_unlock(&g_potretLock);
        }
    }
    guest_status();
    host_log("SIMULASI selesai: %u frame, %u dilukis", frame, dilukis);
    fflush(stdout);
    _exit(0);
}
