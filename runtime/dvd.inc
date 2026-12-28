#ifndef __SWITCH__
void sim_ganti(const char *path, FILE *f, uint64_t at, uint8_t *buf, uint32_t n);   // sim/host.cpp
#endif
// Pembacaan disc: FST asli (fst.bin) dimuat ke memori guest agar DVDOpen bawaan game bekerja,
// lalu DVDRead* dilayani dari folder game/ di SD. Disertakan dari guest.cpp.
namespace {
struct DiscFile { uint32_t start, size; std::string path; };   // start = offset disc >> 2
std::vector<DiscFile> g_disc;
std::string g_gameDir;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

extern "C" int guest_load_fst(const char *fstPath, const char *gameDir) {
    FILE *f = std::fopen(fstPath, "rb");
    if (!f) { host_log("tidak bisa membuka %s", fstPath); return 1; }
    std::vector<uint8_t> d;
    uint8_t buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    const uint32_t count = d.size() >= 12 ? be32(&d[8]) : 0;
    if (!count || count > d.size() / 12 || d.size() > 0x200000) { host_log("fst.bin tidak valid"); return 2; }
    const uint32_t names = count * 12;
    g_gameDir = gameDir;
    nand_set_root(gameDir);
    std::vector<std::pair<std::string, uint32_t>> dirs{{"", count}};
    for (uint32_t i = 1; i < count; i++) {
        while (dirs.size() > 1 && i >= dirs.back().second) dirs.pop_back();
        const uint32_t a = be32(&d[i * 12]), b = be32(&d[i * 12 + 4]), c = be32(&d[i * 12 + 8]);
        std::string name;
        for (size_t p = names + (a & 0xFFFFFF); p < d.size() && d[p]; p++) name += static_cast<char>(d[p]);
        const std::string path = dirs.back().first + "/" + name;
        if (a >> 24) dirs.push_back({path, c});
        else g_disc.push_back({b, c, path});
    }
    // FST ditaruh di ujung atas MEM1, seperti yang dilakukan apploader
    const uint32_t size = (static_cast<uint32_t>(d.size()) + 31) & ~31u, at = 0x817FE000u - size;
    for (uint32_t i = 0; i < d.size(); i++) MemoryInline::Write8Slow(at + i, d[i]);
    MemoryInline::Write32Slow(0x80000034, at);      // arena hi
    MemoryInline::Write32Slow(0x80000038, at);      // lokasi FST
    MemoryInline::Write32Slow(0x8000003C, size);
    host_log("[dvd] FST dimuat: %zu file di 0x%08X", g_disc.size(), at);
    return 0;
}

// Video dibaca berurutan, sedangkan satu pembacaan dari SD menahan seluruh game. Thread ini membaca 2 MB di depan,
// sehingga permintaan game biasanya tinggal menyalin.
namespace {
constexpr uint64_t kVideoCincin = 2u << 20, kVideoPotong = 128u << 10;
struct {
    pthread_mutex_t kunci = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    std::string path;
    uint64_t awal = 0, isi = 0, ukuran = 0;   // [awal, isi) sudah terbaca; cincin diindeks posisi berkas
    uint32_t versi = 0;                       // naik tiap ganti berkas atau lompat
    uint8_t *cincin = nullptr;
    bool jalan = false;
} g_video;
}
static void *video_thread(void *) {
#ifdef __SWITCH__
    svcSetThreadCoreMask(threadGetCurHandle(), 0, 1);   // hampir selalu menunggu SD
#endif
    static uint8_t potong[kVideoPotong];
    FILE *f = nullptr;
    std::string buka;
    uint64_t di = 0;
    pthread_mutex_lock(&g_video.kunci);
    for (;;) {
        while (g_video.path.empty() || g_video.isi >= g_video.ukuran || g_video.isi - g_video.awal + kVideoPotong > kVideoCincin)
            pthread_cond_wait(&g_video.cv, &g_video.kunci);
        const uint32_t versi = g_video.versi;
        const uint64_t at = g_video.isi, n = std::min(kVideoPotong, g_video.ukuran - at);
        const std::string path = g_video.path;
        pthread_mutex_unlock(&g_video.kunci);
        if (buka != path) { if (f) std::fclose(f); f = std::fopen(path.c_str(), "rb"); buka = path; di = 0; if (f) std::setvbuf(f, nullptr, _IONBF, 0); }
        if (f && di != at) std::fseek(f, long(at), SEEK_SET);
        const size_t dapat = f ? std::fread(potong, 1, n, f) : 0;
        di = at + dapat;
        std::memset(potong + dapat, 0, n - dapat);
        pthread_mutex_lock(&g_video.kunci);
        if (versi != g_video.versi) continue;
        const uint64_t p = at % kVideoCincin, a = std::min(n, kVideoCincin - p);
        std::memcpy(g_video.cincin + p, potong, a);
        std::memcpy(g_video.cincin, potong + a, n - a);
        g_video.isi = at + n;
        pthread_cond_broadcast(&g_video.cv);
    }
    return nullptr;
}
static bool video_baca(const std::string &path, uint64_t at, uint8_t *ke, uint32_t len) {
    if (len > kVideoCincin - kVideoPotong) return false;
    pthread_mutex_lock(&g_video.kunci);
    if (!g_video.jalan) {
        g_video.cincin = static_cast<uint8_t *>(std::malloc(kVideoCincin));
        pthread_t t;
        if (!g_video.cincin || pthread_create(&t, nullptr, video_thread, nullptr)) { pthread_mutex_unlock(&g_video.kunci); return false; }
        g_video.jalan = true;
    }
    if (path != g_video.path) {
        FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) { pthread_mutex_unlock(&g_video.kunci); return false; }
        std::fseek(f, 0, SEEK_END);
        g_video.path = path; g_video.ukuran = uint64_t(std::ftell(f)); g_video.awal = g_video.isi = at; g_video.versi++;
        std::fclose(f);
    } else if (at < g_video.awal || at > g_video.isi) { g_video.awal = g_video.isi = at; g_video.versi++; }
    g_video.awal = at;
    const uint64_t akhir = std::min<uint64_t>(at + len, g_video.ukuran);
    pthread_cond_broadcast(&g_video.cv);
    while (g_video.isi < akhir) pthread_cond_wait(&g_video.cv, &g_video.kunci);
    const uint64_t ada = akhir > at ? akhir - at : 0, p = at % kVideoCincin, a = std::min(ada, kVideoCincin - p);
    std::memcpy(ke, g_video.cincin + p, a);
    std::memcpy(ke + a, g_video.cincin, ada - a);
    std::memset(ke + ada, 0, len - ada);
    pthread_cond_broadcast(&g_video.cv);
    pthread_mutex_unlock(&g_video.kunci);
    return true;
}

// 24 pembacaan terakhir, ditulis ke log bila game menampilkan layar galatnya
struct Bacaan { std::string path; uint32_t offset, len, dst; };
static Bacaan g_bacaan[24];
static uint32_t g_nbacaan;
static void dvd_terakhir() {
    for (uint32_t i = g_nbacaan > 24 ? g_nbacaan - 24 : 0; i < g_nbacaan; i++) {
        const Bacaan &b = g_bacaan[i % 24];
        host_log("[galat] baca %s offset=0x%X len=0x%X -> 0x%08X", b.path.c_str(), b.offset, b.len, b.dst);
    }
}
typedef std::vector<std::pair<uint32_t, FILE *>> DiscBuka;   // satu untuk tiap thread host yang membaca
static const DiscFile *disc_cari(uint32_t start) {
    for (const DiscFile &e : g_disc) if (e.start == start) return &e;
    host_log("[dvd] tidak ada file dengan awal 0x%08X", start);
    return nullptr;
}
static bool disc_video(const DiscFile &e) { return e.path.compare(0, 7, "/movie/") == 0; }
static void disc_catat(const DiscFile &e, uint32_t info, uint32_t dst, uint32_t len, uint32_t offset) {
    MemoryInline::Write32Slow(info + 0x0C, 0);      // state = selesai
    g_bacaan[g_nbacaan++ % 24] = {e.path, offset, len, dst};
#ifndef __SWITCH__   // hanya simulasi: di Switch ratusan baris ini memperlambat pemuatan
    static int n;
    if (n++ < 400) host_log("[dvd] baca %s offset=0x%X len=0x%X -> 0x%08X", e.path.c_str(), offset, len, dst);
#endif
}
// baca ke `ram`, atau ke alamat guest `dst` bila tujuannya bukan RAM utuh (ram = NULL)
static void disc_isi(DiscBuka &open, const DiscFile &e, uint8_t *ram, uint32_t dst, uint32_t len, uint32_t offset) {
    // file dibiarkan terbuka: membuka ulang di SD lambat, dan musik membaca potongan terus-menerus
    FILE *f = nullptr;
    for (auto &o : open)
        if (o.first == e.start) f = o.second;
    if (!f && (f = std::fopen((g_gameDir + e.path).c_str(), "rb"))) {
        if (open.size() >= 8) { std::fclose(open.front().second); open.erase(open.begin()); }
        open.push_back({e.start, f});
    }
    if (!f) host_log("[dvd] file tidak ada: %s (diisi nol)", e.path.c_str());
    else std::fseek(f, offset, SEEK_SET);
    const uint64_t t0 = host_us();
    // dibaca per potongan besar lalu disalin sekaligus: menyalin byte demi byte membuat loading tersendat
    constexpr uint32_t kPotong = 256 * 1024;
    std::vector<uint8_t> buf(std::min(len, kPotong));
    for (uint32_t done = 0; done < len;) {
        const uint32_t want = std::min(kPotong, len - done);
        const size_t got = f ? std::fread(buf.data(), 1, want, f) : 0;
        std::memset(buf.data() + got, 0, want - got);
#ifndef __SWITCH__
        sim_ganti(e.path.c_str(), f, offset + done, buf.data(), want);   // data uji yang tidak lengkap
#endif
        if (ram) std::memcpy(ram + done, buf.data(), want);
        else for (uint32_t i = 0; i < want; i++) MemoryInline::Write8Slow(dst + done + i, buf[i]);
        done += want;
    }
    const uint64_t lama = host_us() - t0;
    static int lambat;
    if (lama > 100000 && lambat++ < 200) host_log("[dvd] lambat %llu ms untuk %u KB dari %s", (unsigned long long)(lama / 1000), len >> 10, e.path.c_str());
    __atomic_fetch_add(&g_perf[PERF_DISC], lama, __ATOMIC_RELAXED);
}
// baca `len` byte dari file yang diwakili DVDFileInfo ke memori guest; seluruh game menunggu
static uint32_t dvd_read(uint32_t info, uint32_t dst, uint32_t len, uint32_t offset) {
    const DiscFile *e = disc_cari(MemoryInline::Read32Slow(info + 0x30));
    if (!e) { MemoryInline::Write32Slow(info + 0x0C, 0); return 0xFFFFFFFFu; }
    disc_catat(*e, info, dst, len, offset);
    uint8_t *ram = const_cast<uint8_t *>(guest_ptr(dst, len));
    if (disc_video(*e) && ram) {
        const uint64_t t0 = host_us();
        const bool ok = video_baca(g_gameDir + e->path, offset, ram, len);
        __atomic_fetch_add(&g_perf[PERF_DISC], host_us() - t0, __ATOMIC_RELAXED);
        if (ok) return len;
    }
    static DiscBuka buka;
    disc_isi(buka, *e, ram, dst, len, offset);
    return len;
}
