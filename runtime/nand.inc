// Penyimpanan internal Wii (NAND): tempat game menyimpan save. Ditiru di lapisan IOS, dipetakan ke folder
// "save" di samping folder game. Hanya data game (/title/0001xxxx/...) dan /tmp; berkas sistem tidak disentuh.
// Disertakan dari ios.inc.
#include <dirent.h>
#include <map>
#include <sys/stat.h>
#include <unistd.h>

static std::string g_nandRoot;                 // diisi saat fst dimuat
static std::map<uint32_t, FILE *> g_nandFiles; // fd -> berkas yang terbuka
namespace {
struct NandDone { uint32_t cb, result, data; };
std::deque<NandDone> g_nandDone;               // callback async: diantar belakangan, seperti di Wii
}
enum : int32_t { NAND_OK = 0, NAND_INVALID = -101, NAND_EXISTS = -105, NAND_NOENT = -106, NAND_LAIN = 1 };

// Save dari NRO versi lama (system/nand/title/00010004/5335534a/data) disalin sekali; aslinya tidak dihapus.
static void nand_pindah_lama(const std::string &dasar) {
    const std::string dari = dasar + "/system/nand/title/00010004/5335534a/data";
    std::string ke = g_nandRoot;
    for (const char *s : {"/title", "/00010000", "/5335534a", "/data"}) { ke += s; ::mkdir(ke.c_str(), 0777); }
    DIR *d = ::opendir(dari.c_str());
    if (!d) return;
    while (const dirent *e = ::readdir(d)) {
        const std::string a = dari + "/" + e->d_name, b = ke + "/" + e->d_name;
        struct stat st;
        if (::stat(a.c_str(), &st) || !S_ISREG(st.st_mode) || !::stat(b.c_str(), &st)) continue;
        FILE *f = std::fopen(a.c_str(), "rb"), *g = f ? std::fopen(b.c_str(), "wb") : nullptr;
        static uint8_t buf[65536];
        for (size_t n; g && (n = std::fread(buf, 1, sizeof buf, f)) > 0;) std::fwrite(buf, 1, n, g);
        if (f) std::fclose(f);
        if (g) std::fclose(g);
        host_log("[nand] save lama disalin: %s", e->d_name);
    }
    ::closedir(d);
}
static void nand_set_root(const std::string &filesDir) {   // .../Inazuma-Switch/game/files -> .../Inazuma-Switch/save
    std::string d = filesDir;
    for (int up = 0; up < 2; up++) {
        while (!d.empty() && d.back() == '/') d.pop_back();
        const size_t s = d.rfind('/');
        d = s == std::string::npos ? std::string(".") : d.substr(0, s);
    }
    g_nandRoot = d + "/save";
    ::mkdir(g_nandRoot.c_str(), 0777);
    nand_pindah_lama(d);
}
static bool nand_path(const std::string &p) {
    return (p.rfind("/title/0001", 0) == 0 || p == "/tmp" || p.rfind("/tmp/", 0) == 0) && p.find("..") == std::string::npos;
}
static std::string nand_host(const std::string &p) { return g_nandRoot + p; }
static void nand_mkdirs(const std::string &p) {   // semua induk dari p (path NAND)
    for (size_t s = p.find('/', 1); s != std::string::npos; s = p.find('/', s + 1))
        ::mkdir(nand_host(p.substr(0, s)).c_str(), 0777);
}
static bool nand_exists(const std::string &p, bool *dir = nullptr) {
    struct stat st;
    if (::stat(nand_host(p).c_str(), &st)) return false;
    if (dir) *dir = S_ISDIR(st.st_mode);
    return true;
}
static std::string nand_str(uint32_t a) {
    std::string s;
    for (const uint8_t *p; s.size() < 64 && (p = guest_ptr(a++, 1)) && *p;) s += static_cast<char>(*p);
    return s;
}
static void nand_put32(uint32_t a, uint32_t v) { if (guest_ptr(a, 4)) MemoryInline::Write32Slow(a, v); }
static void nand_put8(uint32_t a, uint8_t v) { if (guest_ptr(a, 1)) MemoryInline::Write8Slow(a, v); }
static uint32_t nand_get32(uint32_t a) { return guest_ptr(a, 4) ? MemoryInline::Read32Slow(a) : 0; }
static bool nand_is_file(uint32_t fd) { return g_nandFiles.count(fd) != 0; }

static int32_t nand_open(const std::string &path, uint32_t fd) {
    bool dir = false;
    if (!nand_exists(path, &dir) || dir) return NAND_NOENT;
    FILE *f = std::fopen(nand_host(path).c_str(), "r+b");
    if (!f) return NAND_NOENT;
    g_nandFiles[fd] = f;
    return static_cast<int32_t>(fd);
}
static int32_t nand_close(uint32_t fd) {
    std::fclose(g_nandFiles[fd]);
    g_nandFiles.erase(fd);
    return NAND_OK;
}
static int32_t nand_rw(uint32_t fd, uint32_t buf, uint32_t len, bool write) {
    uint8_t *p = len ? const_cast<uint8_t *>(static_cast<const uint8_t *>(guest_ptr(buf, len))) : nullptr;
    if (len && !p) return NAND_INVALID;
    FILE *f = g_nandFiles[fd];
    std::fseek(f, std::ftell(f), SEEK_SET);   // wajib saat berganti antara baca dan tulis
    if (!len) return 0;
    const size_t n = write ? std::fwrite(p, 1, len, f) : std::fread(p, 1, len, f);
    if (write) std::fflush(f);
    return static_cast<int32_t>(n);
}
static int32_t nand_seek(uint32_t fd, int32_t off, uint32_t whence) {
    FILE *f = g_nandFiles[fd];
    if (whence > 2 || std::fseek(f, off, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END)) return NAND_INVALID;
    return static_cast<int32_t>(std::ftell(f));
}
static int32_t nand_file_stats(uint32_t fd, uint32_t out) {
    FILE *f = g_nandFiles[fd];
    const long pos = std::ftell(f);
    std::fseek(f, 0, SEEK_END);
    nand_put32(out, static_cast<uint32_t>(std::ftell(f)));
    nand_put32(out + 4, static_cast<uint32_t>(pos));
    std::fseek(f, pos, SEEK_SET);
    return NAND_OK;
}
// ioctl /dev/fs. NAND_LAIN = bukan urusan kita (berkas sistem)
static int32_t nand_fs_ioctl(uint32_t cmd, uint32_t in, uint32_t out) {
    if (cmd == 2) {   // GetStats: ruang kosong lega
        const uint32_t v[7] = {0x4000, 0x6000, 0x100, 0, 0x300, 0x1000, 0x40};
        for (int i = 0; i < 7; i++) nand_put32(out + i * 4, v[i]);
        return NAND_OK;
    }
    if (cmd != 3 && cmd != 5 && cmd != 6 && cmd != 7 && cmd != 8 && cmd != 9) return NAND_LAIN;
    const std::string p = nand_str(cmd == 3 || cmd == 5 || cmd == 9 ? in + 6 : in);
    if (!nand_path(p)) return NAND_LAIN;
    bool dir = false;
    const bool ada = nand_exists(p, &dir);
    int32_t r = NAND_OK;
    if (cmd == 3 || cmd == 9) {
        if (ada) r = NAND_EXISTS;
        else {
            nand_mkdirs(p);
            if (cmd == 3) r = ::mkdir(nand_host(p).c_str(), 0777) ? NAND_INVALID : NAND_OK;
            else if (FILE *f = std::fopen(nand_host(p).c_str(), "wb")) std::fclose(f);
            else r = NAND_INVALID;
        }
    } else if (!ada) r = NAND_NOENT;
    else if (cmd == 6) {   // GetAttr: pemilik, grup, path, izin baca-tulis
        for (uint32_t i = 0; i < 0x4C; i++) nand_put8(out + i, 0);
        for (uint32_t i = 0; i < p.size() && i < 63; i++) nand_put8(out + 6 + i, p[i]);
        nand_put8(out + 70, 3);
        nand_put8(out + 71, 3);
    } else if (cmd == 7) {
        r = (dir ? ::rmdir(nand_host(p).c_str()) : std::remove(nand_host(p).c_str())) ? NAND_INVALID : NAND_OK;
    } else if (cmd == 8) {
        const std::string to = nand_str(in + 64);
        if (!nand_path(to)) return NAND_INVALID;
        nand_mkdirs(to);
        if (p != to) {
            std::remove(nand_host(to).c_str());   // FAT tidak menimpa saat ganti nama
            if (std::rename(nand_host(p).c_str(), nand_host(to).c_str())) r = NAND_INVALID;
        }
    }
    host_log("[nand] perintah %u \"%s\" = %d", cmd, p.c_str(), r);
    return r;
}
// ioctlv /dev/fs dan /dev/es. vec = daftar {alamat, panjang}
static int32_t nand_ioctlv(const std::string &dev, uint32_t cmd, uint32_t nin, uint32_t vec) {
    auto addr = [vec](uint32_t i) { return nand_get32(vec + i * 8); };
    if (dev == "/dev/es" && (cmd == 0x1D || cmd == 0x20)) {   // GetDataDir, GetTitleID
        uint32_t id = nand_get32(0x80000000u);
        if (!id) id = 0x5335534Au;   // "S5SJ"
        if (cmd == 0x20) { nand_put32(addr(0), 0x00010000u); nand_put32(addr(0) + 4, id); return NAND_OK; }
        char path[40];
        std::snprintf(path, sizeof path, "/title/00010000/%08x/data", static_cast<unsigned>(id));
        for (uint32_t i = 0; i <= std::strlen(path); i++) nand_put8(addr(1) + i, path[i]);
        nand_mkdirs(std::string(path) + "/");
        ::mkdir(nand_host("/tmp").c_str(), 0777);
        host_log("[nand] folder save: %s", nand_host(path).c_str());
        return NAND_OK;
    }
    if (dev != "/dev/fs" || (cmd != 4 && cmd != 12)) return NAND_LAIN;
    const std::string p = nand_str(addr(0));
    if (cmd == 4 && !nand_path(p)) return NAND_LAIN;
    bool dir = false;
    const bool ada = nand_path(p) && nand_exists(p, &dir);
    DIR *d = ada && dir ? ::opendir(nand_host(p).c_str()) : nullptr;
    if (cmd == 4 && !d) return ada ? NAND_INVALID : NAND_NOENT;   // berkas biasa: "bukan folder"
    std::vector<std::string> names;
    while (const dirent *e = d ? ::readdir(d) : nullptr)
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) names.push_back(e->d_name);
    if (d) ::closedir(d);
    // GetUsage (dipakai NANDCheck sebelum menyimpan) juga menanyai folder sistem Wii yang tidak ada di sini
    // (/meta, /ticket, /title/00010001..07): tetap harus berhasil, kalau tidak game batal menyimpan
    if (cmd == 12) {
        nand_put32(addr(1), 1 + names.size());
        nand_put32(addr(2), 1 + names.size());
    } else if (nin == 1) {
        nand_put32(addr(1), names.size());
    } else {
        const uint32_t max = nand_get32(addr(1));
        uint32_t at = addr(2), n = 0;
        for (const std::string &s : names) {
            if (n == max) break;
            for (uint32_t i = 0; i <= s.size(); i++) nand_put8(at++, s.c_str()[i]);
            n++;
        }
        nand_put32(addr(3), n);
    }
    host_log("[nand] %s \"%s\" = %u isi", cmd == 4 ? "baca folder" : "pemakaian", p.c_str(), static_cast<unsigned>(names.size()));
    return NAND_OK;
}
