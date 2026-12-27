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
// baca `len` byte dari file yang diwakili DVDFileInfo ke memori guest
static uint32_t dvd_read(uint32_t info, uint32_t dst, uint32_t len, uint32_t offset) {
    const uint32_t start = MemoryInline::Read32Slow(info + 0x30);
    MemoryInline::Write32Slow(info + 0x0C, 0);      // state = selesai
    for (const DiscFile &e : g_disc) {
        if (e.start != start) continue;
        static int n;
        g_bacaan[g_nbacaan++ % 24] = {e.path, offset, len, dst};
#ifndef __SWITCH__   // hanya simulasi: di Switch ratusan baris ini memperlambat pemuatan
        if (n++ < 400) host_log("[dvd] baca %s offset=0x%X len=0x%X -> 0x%08X", e.path.c_str(), offset, len, dst);
#endif
        // file dibiarkan terbuka: membuka ulang di SD lambat, dan musik membaca potongan terus-menerus
        static std::vector<std::pair<uint32_t, FILE *>> open;
        FILE *f = nullptr;
        for (auto &o : open)
            if (o.first == start) f = o.second;
        if (!f && (f = std::fopen((g_gameDir + e.path).c_str(), "rb"))) {
            if (open.size() >= 8) { std::fclose(open.front().second); open.erase(open.begin()); }
            open.push_back({start, f});
        }
        if (!f) host_log("[dvd] file tidak ada: %s (diisi nol)", e.path.c_str());
        else std::fseek(f, offset, SEEK_SET);
        const uint64_t t0 = host_us();
        // dibaca per potongan besar lalu disalin sekaligus: menyalin byte demi byte membuat loading tersendat
        static uint8_t buf[256 * 1024];
        uint8_t *ram = const_cast<uint8_t *>(guest_ptr(dst, len));   // NULL bila tujuan bukan RAM utuh
        for (uint32_t done = 0; done < len;) {
            const uint32_t want = std::min<uint32_t>(sizeof buf, len - done);
            const size_t got = f ? std::fread(buf, 1, want, f) : 0;
            std::memset(buf + got, 0, want - got);
#ifndef __SWITCH__
            sim_ganti(e.path.c_str(), f, offset + done, buf, want);   // data uji yang tidak lengkap
#endif
            if (ram) std::memcpy(ram + done, buf, want);
            else for (uint32_t i = 0; i < want; i++) MemoryInline::Write8Slow(dst + done + i, buf[i]);
            done += want;
        }
        const uint64_t lama = host_us() - t0;
        static int lambat;
        if (lama > 100000 && lambat++ < 200) host_log("[dvd] lambat %llu ms untuk %u KB dari %s", (unsigned long long)(lama / 1000), len >> 10, e.path.c_str());
        g_perf[PERF_DISC] += lama;
        return len;
    }
    host_log("[dvd] tidak ada file dengan awal 0x%08X", start);
    return 0xFFFFFFFFu;
}
// Di Wii, callback pembacaan datang lewat interupsi, belakangan. Di sini dipanggil seketika: game dan NW4R memeriksa
// keadaan DVDCommandBlock atau berputar menunggunya tanpa memberi celah lain.
static void dvd_read_async(CpuContext *c) {
    const uint32_t info = c->gpr[3], cb = c->gpr[7];
    const uint32_t result = dvd_read(info, c->gpr[4], c->gpr[5], c->gpr[6]);
    ios_reply(c, cb, result, info);
    c->gpr[3] = 1;
}
