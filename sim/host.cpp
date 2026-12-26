// Simulasi di PC (x86-64): pengganti runtime/main.cpp milik Switch.
// Pakai: sim <main.dol> <detik> <fst.bin> <folder files> [skrip tombol]. Config dan save di SIM_DIR.
//
// Skrip, satu perintah per baris:
//   wait MS | press TOMBOL MS | potret NAMA.ppm | poke ALAMAT KATA | quit
//   until H L DETIK TOMBOL     tekan berulang sampai adegan H/L (L -1: apa saja; TOMBOL -: tanpa tombol)
//   tugas FUNGSI DETIK TOMBOL  tekan berulang sampai layar menu menjalankan fungsi itu
//   belok H L H2 L2 [ALAMAT KATA]  begitu game meminta adegan H/L, ganti tujuannya
#include "alamat.h"
#include "config.h"
#include "gx_frame.h"
#include "host.h"
#include "layar.h"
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
#include <time.h>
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
    const int64_t left = (int64_t)g_audioIn - (int64_t)((host_us() - g_audioStart) * 32 / 1000);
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
void sim_ganti(const char *path, FILE *f, uint64_t at, uint8_t *buf, uint32_t size) {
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
            const uint64_t b = std::max(o, at), z = std::min(o + g.fromSize, at + size);
            if (b < z) (void)!pread(fileno(f), buf + (b - at), z - b, off_t(g.from + (b - o)));
        }
    }
}

// ---- skrip tombol ----
static volatile uint32_t g_tombol;
static pthread_mutex_t g_potretLock = PTHREAD_MUTEX_INITIALIZER;
static std::string g_potret;        // nama berkas yang diminta
static volatile sig_atomic_t g_done;
// rincian frame yang dipotret: tekstur tiap gambar di log, dan semua teksturnya dalam satu lembar PPM
static void rinci(const GxFrame &fr, const std::string &nama) {
    std::map<uint64_t, std::pair<int, const GxTexture *>> semua;
    std::map<std::string, int> sudah;
    int no = 0;
    for (const GxPerintah &p : fr.perintah) {
        if (p.jenis != GX_GAMBAR) { host_log("[rinci] perintah %d dari %d,%d %dx%d ke %dx%d format %u", p.jenis, p.asal[0], p.asal[1], p.asal[2], p.asal[3], p.w, p.h, p.format); continue; }
        const GxPipe &k = fr.pipa[p.pipa];
        char b[600]; int n = snprintf(b, sizeof b, "pipa=%u tahap=%u kanal=%u tex=%u ind=%u campur=%X dalam=%X buang=%X xf=%X", p.pipa, k.spek[GX_SPEK_VERT], k.spek[4], k.spek[5], k.spek[GX_SPEK_VERT + 83], k.campur, k.dalam, k.bentuk, k.spek[0]);
        for (int m = 0; m < 8; m++) {
            if (p.ikat[m].salinan) n += snprintf(b + n, sizeof b - n, " %d:SALIN(%X s%08X)", m, p.ikat[m].salinan, p.ikat[m].sampler);
            else if (const GxTexture *t = p.ikat[m].tex.get()) {
                auto it = semua.emplace(t->id, std::make_pair(int(semua.size()), t)).first;
                n += snprintf(b + n, sizeof b - n, " %d:#%d(%07X %dx%d f%u m%d s%08X)", m, it->second.first, t->alamat, t->w, t->h, t->format, t->tingkat, p.ikat[m].sampler);
            }
        }
        if (sudah[b]++ == 0 && no++ < 90) host_log("[rinci] n=%u %s", p.jumlah, b);
    }
    const int S = 96, K = 16, L = (int(semua.size()) + K - 1) / K;
    std::vector<uint8_t> px(size_t(S * K) * (S * std::max(L, 1)) * 3, 60);
    for (auto &[id, v] : semua) {
        const GxTexture *t = v.second;
        for (int y = 0; y < S - 2; y++) for (int x = 0; x < S - 2; x++) {
            const int u = x * t->w / (S - 2), w = y * t->h / (S - 2);
            uint8_t c[4];
            if (t->bc1) {
                const uint8_t *q = &t->px[size_t((w / 4) * ((t->w + 3) / 4) + u / 4) * 8];
                const uint32_t a = q[0] | q[1] << 8, d = q[2] | q[3] << 8, i = (q[4 + w % 4] >> (2 * (u % 4))) & 3;
                const int e[2][3] = {{int(a >> 11) * 8, int(a >> 5 & 63) * 4, int(a & 31) * 8}, {int(d >> 11) * 8, int(d >> 5 & 63) * 4, int(d & 31) * 8}};
                for (int k = 0; k < 3; k++) c[k] = uint8_t(i == 0 ? e[0][k] : i == 1 ? e[1][k] : i == 2 ? (2 * e[0][k] + e[1][k]) / 3 : (e[0][k] + 2 * e[1][k]) / 3);
            } else memcpy(c, &t->px[(size_t(w) * t->w + u) * 4], 4);
            memcpy(&px[(size_t(v.first / K * S + y) * (S * K) + v.first % K * S + x) * 3], c, 3);
        }
    }
    if (FILE *f = fopen(ina_path(("tekstur_" + nama).c_str()).c_str(), "wb")) { fprintf(f, "P6 %d %d 255\n", S * K, S * std::max(L, 1)); fwrite(px.data(), 1, px.size(), f); fclose(f); }
}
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
    for (int i = 0; i < g_nbelok; i++) {
        const Belok &b = g_belok[i];
        if (b.h != int(h) || b.l != int(l)) continue;
        if (b.at) poke(uint32_t(b.at), uint32_t(b.kata));
        host_log("[skrip] belok %d/%d -> %ld/%ld", int(h), int(l), b.h2, b.l2);
        h = uint32_t(b.h2); l = uint32_t(b.l2);
        return;
    }
}
// Heap NW4R (MEMExpHeap) milik game, handle di shdsys: MEM1 dan MEM2. Laporkan sekali saat pertama kali rusak.
void sim_heap(const char *kapan) {
    static bool rusak;
    if (rusak) return;
    for (uint32_t h : {word(0x809023A8), word(0x809023AC)}) {
        if (!h || word(h) != 0x45585048u) continue;   // "EXPH"
        const uint32_t awal = word(h + 0x18), akhir = word(h + 0x1C);
        for (uint32_t d : {0x3Cu, 0x44u}) {
            uint32_t lalu = 0, n = 0;
            for (uint32_t b = word(h + d); b; lalu = b, b = word(b + 12), n++) {
                const uint32_t tanda = b >= awal && b < akhir ? word(b) >> 16 : 0, ukuran = tanda ? word(b + 4) : 0;
                if (tanda == (d == 0x3C ? 0x4652u : 0x5544u) && b + 16 + uint64_t(ukuran) <= akhir && word(b + 8) == lalu && n < 200000) continue;
                rusak = true;
                host_log("[heap] RUSAK (%s) heap=%08X daftar=%s blok=%08X tanda=%04X ukuran=%X sebelum=%08X seharusnya=%08X ke-%u", kapan, h, d == 0x3C ? "bebas" : "pakai", b, tanda, ukuran, word(b + 8), lalu, n);
                for (uint32_t a = (b & ~15u) - 64; a < b + 64; a += 16) host_log("[heap] %08X: %08X %08X %08X %08X", a, word(a), word(a + 4), word(a + 8), word(a + 12));
                if (lalu) for (uint32_t a = lalu; a < lalu + 48; a += 16) host_log("[heap] sebelumnya %08X: %08X %08X %08X %08X", a, word(a), word(a + 4), word(a + 8), word(a + 12));
                stack_dump("heap");
                return;
            }
        }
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
static void *skrip_thread(void *path) {
    FILE *f = fopen(static_cast<const char *>(path), "r");
    char b[256], w[100];
    while (f && fgets(b, sizeof b, f)) {
        long a = 0, c = 0, d = 0;
        Belok x{};
        if (sscanf(b, " press %99s %ld", w, &a) == 2) ketuk(w, a, 60);
        else if (sscanf(b, " wait %ld", &a) == 1) ms(a);
        else if (sscanf(b, " until %ld %ld %ld %99s", &a, &c, &d, w) == 4) {
            const time_t habis = time(nullptr) + d;
            auto sampai = [&] { return int(word(kAdegan)) == a && (c < 0 || int(word(kSubAdegan)) == c); };
            while (!sampai() && time(nullptr) < habis) ketuk(w, 150, 700);
            host_log("[skrip] until %ld/%ld: %s", a, c, sampai() ? "SAMPAI" : "WAKTU HABIS");
        } else if (sscanf(b, " tugas %lx %ld %99s", &a, &c, w) == 3) {
            const time_t habis = time(nullptr) + c;
            while (tugas_menu() != uint32_t(a) && time(nullptr) < habis) ketuk(w, 150, 1200);
            host_log("[skrip] tugas %lx: %s", a, tugas_menu() == uint32_t(a) ? "SAMPAI" : "WAKTU HABIS");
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
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 256u << 20);
    pthread_t t, s;
    if (pthread_create(&t, &at, guest_thread, nullptr)) { perror("thread"); return 1; }
    if (argc > 5) pthread_create(&s, nullptr, skrip_thread, argv[5]);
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
        if (!gx_take_frame(fr)) { usleep(1000); continue; }
        frame++;
        pthread_mutex_lock(&g_potretLock); const std::string nama = g_potret; pthread_mutex_unlock(&g_potretLock);
        // hanya melukis menjelang potret: 12 frame dulu agar salinan EFB terisi
        if (nama.empty()) { sisa = 0; if (!getenv("SIM_LUKIS")) continue; }
        else if (!sisa) sisa = 13;
        const bool ambil = !nama.empty() && --sisa == 0;
        dilukis++;
        const bool ok = gambar && layar_gambar(&fr, config().lebar, ambil ? ina_path(nama.c_str()).c_str() : nullptr);
        if (ambil) {
            size_t n = 0;
            for (const GxPerintah &p : fr.perintah) n += p.jenis == GX_GAMBAR;
            if (getenv("SIM_RINCI")) {
                rinci(fr, nama);
                if (nama.find("tanding") != std::string::npos) {   // tiap pipeline digambar sendiri-sendiri
                    for (size_t k = 0; k < fr.pipa.size() && k < 40; k++) {
                        GxFrame satu = fr;
                        satu.perintah.clear();
                        for (const GxPerintah &p : fr.perintah) if (p.jenis != GX_GAMBAR || p.pipa == k) satu.perintah.push_back(p);
                        char f[64]; snprintf(f, sizeof f, "pipa/p%02zu.ppm", k);
                        layar_gambar(&satu, true, ina_path(f).c_str());
                        const GxPipe &q = fr.pipa[k];
                        std::string s; char b[24];
                        for (uint32_t i = 0; i < GX_SPEK; i++) if (q.spek[i]) { snprintf(b, sizeof b, " %u:%X", i < GX_SPEK_VERT ? i : i - GX_SPEK_VERT + 32, q.spek[i]); s += b; }
                        host_log("[pipa] %zu%s", k, s.c_str());
                    }
                }
            }
            host_log("[potret] %s %s: %zu gambar, %zu vertex byte, %zu register byte, %zu pipeline", nama.c_str(), ok ? "ok" : "GAGAL", n, fr.vertex.size(), fr.reg.size(), fr.pipa.size());
            pthread_mutex_lock(&g_potretLock); g_potret.clear(); pthread_mutex_unlock(&g_potretLock);
        }
    }
    guest_status();
    host_log("SIMULASI selesai: %u frame, %u dilukis", frame, dilukis);
    fflush(stdout);
    _exit(0);
}
