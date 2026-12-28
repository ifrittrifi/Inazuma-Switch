// Perpindahan thread game. Penjadwal asli game (SelectThread) tetap dipakai; yang diganti hanya
// OSLoadContext: tiap OSThread punya tumpukan host sendiri (fiber.cpp) dan register CPU disimpan per thread.
// Game membuat thread baru di setiap jurus, jadi yang sudah selesai harus dilepas agar tumpukannya dipakai lagi.
// Disertakan dari guest.cpp.
extern "C" void __real_func_80289AE0(CpuContext *);   // OSSaveContext

namespace {
struct GuestThread {
    Fiber *fiber;
    CpuContext cpu;
    uint32_t context;      // alamat OSContext (= OSThread); 0 = belum diketahui
    uint32_t entry, exit;
    bool asli;             // thread host pertama, tidak pernah dilepas
};
GuestThread *g_me;                                            // thread yang sedang berjalan
std::vector<std::pair<uint32_t, GuestThread *>> g_threads;    // OSContext -> thread
GuestThread *g_buang;                                         // selesai, dilepas begitu tumpukannya ditinggalkan
uint32_t g_threadBaru, g_threadLepas;
constexpr uint32_t kThreadState = 0x2C8;                      // u16 di OSThread: 0 = selesai, 8 = selesai menunggu join
}
static void tunggu_lepas(GuestThread *t);                     // tunggu.inc

static uint32_t be32_at(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static GuestThread *thread_find(uint32_t context) {
    for (auto &t : g_threads)
        if (t.first == context) return t.second;
    return nullptr;
}
static void thread_lepas(GuestThread *t) {      // bukan yang sedang berjalan
    if (t->asli) return;
    tunggu_lepas(t);
    fiber_free(t->fiber);
    delete t;
    g_threadLepas++;
}
static void thread_buang() {
    if (GuestThread *t = g_buang) { g_buang = nullptr; thread_lepas(t); }
}
static void thread_forget(uint32_t context) {   // struct OSThread dipakai ulang oleh OSCreateThread
    for (size_t i = 0; i < g_threads.size(); i++) {
        GuestThread *t = g_threads[i].second;
        if (g_threads[i].first != context) continue;
        g_threads.erase(g_threads.begin() + i);
        if (t != g_me) thread_lepas(t);
        else t->context = 0;                    // sudah selesai tetapi tumpukannya masih dipakai menganggur
        return;
    }
}
static bool thread_selesai(uint32_t context) {
    const uint32_t s = MemoryInline::Read16Slow(context + kThreadState);
    return s == 0 || s == 8;
}
static GuestThread *thread_current() {
    if (!g_me) g_me = new GuestThread{fiber_adopt(), {}, 0, 0, 0, true};
    return g_me;
}

static void thread_save_context(CpuContext *c) {
    // hanya panggilan dari SelectThread yang menandai pemilik konteks
    if (c->lr == kPemanggilSaveContext) {
        GuestThread *me = thread_current();
        if (me->context != c->gpr[3]) { thread_forget(c->gpr[3]); g_threads.push_back({c->gpr[3], me}); }
        me->context = c->gpr[3];
    }
    __real_func_80289AE0(c);
}

// rantai pemanggil (alamat di kode game) dari rangka tumpukan guest: menunjukkan thread menunggu di mana
static void thread_chain(const char *who, uint32_t context, uint32_t sp) {
    char line[200];
    int at = snprintf(line, sizeof line, "[posisi] %s 0x%08X:", who, context);
    for (int i = 0; i < 14 && at < 180; i++) {
        const uint8_t *p = guest_ptr(sp, 4);
        if (!p) break;
        const uint32_t up = be32_at(p);
        const uint8_t *q = up > sp ? guest_ptr(up + 4, 4) : nullptr;
        if (!q) break;
        at += snprintf(line + at, sizeof line - at, " %08X", be32_at(q));
        sp = up;
    }
    host_log("%s", line);
}
static void thread_report(uint32_t sp_now) {
    thread_chain("aktif", g_me ? g_me->context : 0, sp_now);
    for (auto &t : g_threads)
        if (t.second != g_me) thread_chain("tidur", t.first, t.second->cpu.gpr[1]);
}

static void thread_main(void *arg) {
    GuestThread *t = static_cast<GuestThread *>(arg);
    g_me = t;
    thread_buang();
    g_cpu = t->cpu;
    CpuContextScope scope(&g_cpu);
    for (uint32_t pc : {t->entry, t->exit}) {   // fungsi thread, lalu OSExitThread
        const TranslatedFunctionInfo *f = TranslatedFunctionRegistry::FindByAddressPtr(pc);
        if (!f) { host_log("[thread] fungsi 0x%08X tidak ada", pc); break; }
        f->rawCpuInvoker(&g_cpu);
    }
    host_log("[thread] thread 0x%08X selesai tanpa berpindah", t->context);
    host_guest_halt();
}

static void thread_load_context(CpuContext *c) {
    const uint32_t ctx = c->gpr[3];
    GuestThread *me = thread_current();
    if (ctx == me->context) return;
    GuestThread *next = thread_find(ctx);
    if (!next) {
        for (size_t i = g_threads.size(); i-- > 0;) {   // yang dihentikan thread lain (OSCancelThread)
            GuestThread *t = g_threads[i].second;
            if (t == me || t->asli || !thread_selesai(g_threads[i].first)) continue;
            g_threads.erase(g_threads.begin() + i);
            thread_lepas(t);
        }
        auto reg = [ctx](uint32_t off) { return MemoryInline::Read32Slow(ctx + off); };
        next = new GuestThread{nullptr, *c, ctx, reg(0x198), reg(0x84), false};
        for (int i = 0; i < 32; i++) next->cpu.gpr[i] = reg(i * 4);
        next->cpu.cr = reg(0x80);
        next->cpu.lr = next->exit;
        next->cpu.ctr = reg(0x88);
        next->cpu.xer = reg(0x8C);
        next->cpu.msr = reg(0x19C) | 0x2000;
        next->fiber = fiber_new(thread_main, next);
        if (!next->fiber) { host_log("[thread] memori untuk tumpukan thread habis"); host_guest_halt(); }
        g_threads.push_back({ctx, next});
        if (g_threadBaru++ < 60) host_log("[thread] baru 0x%08X: mulai 0x%08X r1=0x%08X", ctx, next->entry, next->cpu.gpr[1]);
    }
    static int n;
    if (n++ < 40) host_log("[thread] pindah 0x%08X -> 0x%08X", me->context, ctx);
    if (!me->asli && (!me->context || thread_selesai(me->context))) {   // OSExitThread: tidak akan dipilih lagi
        for (size_t i = 0; i < g_threads.size(); i++)
            if (g_threads[i].second == me) { g_threads.erase(g_threads.begin() + i); break; }
        g_buang = me;
    }
    me->cpu = *c;
    g_me = next;
    fiber_switch(me->fiber, next->fiber);
    g_me = me;
    thread_buang();
    *c = me->cpu;
    MkwApplyHostNiMode(c->fpscr);   // semua thread game kini berbagi satu thread host
}
