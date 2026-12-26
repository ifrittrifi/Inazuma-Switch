// HLE IOS (prosesor Starlet tidak ada): setiap permintaan langsung dianggap selesai.
// Callback versi async dipanggil saat itu juga. Disertakan dari guest.cpp.
static std::string guest_str(uint32_t a) {
    std::string s;
    for (const uint8_t *p; s.size() < 128 && (p = guest_ptr(a++, 1)) && *p;) s += static_cast<char>(*p);
    return s;
}
static std::vector<std::string> g_fds;   // indeks = fd
#include "nand.inc"

static uint32_t ios_open_path(uint32_t path) {
    g_fds.push_back(guest_str(path));
    const uint32_t fd = static_cast<uint32_t>(g_fds.size() - 1);
    const int32_t r = nand_path(g_fds[fd]) ? nand_open(g_fds[fd], fd) : static_cast<int32_t>(fd);
    host_log("[ios] open \"%s\" -> %d", g_fds[fd].c_str(), r);
    return static_cast<uint32_t>(r);
}
static void ios_log(const char *op, uint32_t fd, uint32_t arg) {
    static int n;
    if (n++ < 200) host_log("[ios] %s fd=%u (%s) arg=0x%X", op, fd, fd < g_fds.size() ? g_fds[fd].c_str() : "?", arg);
}
// panggil callback guest(hasil, data) lalu pulihkan register pemanggil
static void ios_reply(CpuContext *c, uint32_t cb, uint32_t result, uint32_t data) {
    if (!cb) return;
    const TranslatedFunctionInfo *f = TranslatedFunctionRegistry::FindByAddressPtr(cb);
    if (!f) { host_log("[ios] callback 0x%08X tidak ada", cb); return; }
    const CpuContext saved = *c;
    c->gpr[3] = result;
    c->gpr[4] = data;
    f->rawCpuInvoker(c);
    *c = saved;
}
static void ios_done(CpuContext *c, uint32_t cb, uint32_t result, uint32_t data) {
    ios_reply(c, cb, result, data);
    c->gpr[3] = 0;
}
// Hasil permintaan NAND: langsung untuk versi sync, diantre untuk versi async (cb != 0)
static void ios_finish(CpuContext *c, bool async, uint32_t cb, int32_t result, uint32_t data) {
    if (async) {
        if (cb) g_nandDone.push_back({cb, static_cast<uint32_t>(result), data});
        c->gpr[3] = 0;
    } else
        c->gpr[3] = static_cast<uint32_t>(result);
}
static bool nand_deliver(CpuContext *c) {
    static bool delivering;
    if (delivering || g_nandDone.empty()) return false;
    delivering = true;
    const NandDone d = g_nandDone.front();
    g_nandDone.pop_front();
    ios_reply(c, d.cb, d.result, d.data);
    delivering = false;
    return true;
}
static void ios_open_async(CpuContext *c) {
    const uint32_t cb = c->gpr[5], data = c->gpr[6];
    const bool nand = nand_path(guest_str(c->gpr[3]));
    const uint32_t r = ios_open_path(c->gpr[3]);
    if (nand) ios_finish(c, true, cb, static_cast<int32_t>(r), data);
    else ios_done(c, cb, r, data);
}
static void ios_close(CpuContext *c, bool async) {
    const uint32_t fd = c->gpr[3], cb = c->gpr[4], data = c->gpr[5];
    if (nand_is_file(fd)) { ios_finish(c, async, cb, nand_close(fd), data); return; }
    ios_log(async ? "close_async" : "close", fd, 0);
    if (async) ios_done(c, cb, 0, data);
    else c->gpr[3] = 0;
}
// Baca/tulis/pindah. Berkas di luar NAND: baca dan seek menghasilkan 0, tulis dianggap berhasil
static void ios_rw(CpuContext *c, bool async, bool write) {
    const uint32_t fd = c->gpr[3], buf = c->gpr[4], len = c->gpr[5], cb = c->gpr[6], data = c->gpr[7];
    if (nand_is_file(fd)) { ios_finish(c, async, cb, nand_rw(fd, buf, len, write), data); return; }
    ios_log(write ? "write" : "read", fd, len);
    if (async) ios_done(c, cb, write ? len : 0, data);
    else c->gpr[3] = write ? len : 0;
}
static void ios_seek_async(CpuContext *c) {
    const uint32_t fd = c->gpr[3], off = c->gpr[4], whence = c->gpr[5], cb = c->gpr[6], data = c->gpr[7];
    if (nand_is_file(fd)) { ios_finish(c, true, cb, nand_seek(fd, static_cast<int32_t>(off), whence), data); return; }
    ios_log("seek_async", fd, off);
    ios_done(c, cb, 0, data);
}
static int32_t ios_nand_ioctl(uint32_t fd, uint32_t cmd, uint32_t in, uint32_t out) {
    if (nand_is_file(fd)) return cmd == 11 ? nand_file_stats(fd, out) : NAND_INVALID;
    return fd < g_fds.size() && g_fds[fd] == "/dev/fs" ? nand_fs_ioctl(cmd, in, out) : NAND_LAIN;
}
static void ios_ioctl(CpuContext *c) {
    ios_log("ioctl", c->gpr[3], c->gpr[4]);
    const int32_t r = ios_nand_ioctl(c->gpr[3], c->gpr[4], c->gpr[5], c->gpr[7]);
    c->gpr[3] = static_cast<uint32_t>(r == NAND_LAIN ? 0 : r);
}
static void ios_ioctlv(CpuContext *c) {
    const uint32_t fd = c->gpr[3];
    ios_log("ioctlv", fd, c->gpr[4]);
    const int32_t r = fd < g_fds.size() ? nand_ioctlv(g_fds[fd], c->gpr[4], c->gpr[5], c->gpr[7]) : NAND_LAIN;
    c->gpr[3] = static_cast<uint32_t>(r == NAND_LAIN ? 0 : r);
}
static void ios_ioctl_async(CpuContext *c) {
    const uint32_t fd = c->gpr[3], cmd = c->gpr[4], cb = c->gpr[9], data = c->gpr[10];
    ios_log("ioctl_async", fd, cmd);
    // STM eventhook baru dijawab saat tombol power/reset ditekan
    if (fd < g_fds.size() && g_fds[fd] == "/dev/stm/eventhook") { c->gpr[3] = 0; return; }
    const int32_t r = ios_nand_ioctl(fd, cmd, c->gpr[5], c->gpr[7]);
    if (r != NAND_LAIN) ios_finish(c, true, cb, r, data);
    else ios_done(c, cb, 0, data);
}
// Bluetooth (Wii Remote) belum ada: permintaan async ke /dev/usb tidak pernah dijawab.
// Menjawabnya seketika membuat callback meminta lagi tanpa henti.
static void ios_ioctlv_async(CpuContext *c) {
    const uint32_t fd = c->gpr[3], cb = c->gpr[8], data = c->gpr[9];
    ios_log("ioctlv_async", fd, c->gpr[4]);
    if (fd < g_fds.size() && g_fds[fd].rfind("/dev/usb/", 0) == 0) { c->gpr[3] = 0; return; }
    const int32_t r = fd < g_fds.size() ? nand_ioctlv(g_fds[fd], c->gpr[4], c->gpr[5], c->gpr[7]) : NAND_LAIN;
    if (r != NAND_LAIN) ios_finish(c, true, cb, r, data);
    else ios_done(c, cb, 0, data);
}
