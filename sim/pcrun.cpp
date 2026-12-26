// Runs the Switch build of the game on the PC, under qemu-aarch64 (WSL).
//
// The program loaded is the very ELF the .nro is made from: nothing is
// recompiled or relinked. This loader maps it, writes a jump over the entry of
// each function that talks to the console (system calls, SD card, GPU driver,
// window, audio renderer, controllers) and starts it the way the homebrew
// loader does. Everything above that line is the real thing: the translated
// game, the guest scheduler, the GX command processor, the Vulkan renderer,
// libnx's threads and locks, newlib. (Only the driver itself, NVK, is not: Vulkan
// calls go to the PC's software driver.)
//
// Triangles are drawn only while asked for (`lukis 1`, `potret FILE`): a software
// GPU under qemu takes seconds a frame. The timing is the PC's.
//
//   [PCRUN_SLOW=4] [PCRUN_FILES=1] pcrun ELF SDROOT PADFILE
//
// PADFILE is read while the game runs; append lines to steer it:
//   press A 100 | press L+R 50 | wait 500 | lstick 0 32767 1000 |
//   rstick 1 0 100 | monkey SECONDS SEED | threads | peek PTR OFFSET COUNT |
//   poke PTR OFFSET WORD | quit
#include <switch.h>

#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <deque>
#include <string>
#include <set>
#include <vector>

static void SayGpuLeft();
// --------------------------------------------------------------- helpers

static uint64_t HostNs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
}
static const uint64_t g_startNs = HostNs();
// PCRUN_SLOW=N: the console's clock runs N times slower than ours, so a PC that
// needs N times as long for a frame still plays at the game's own speed.
static const uint64_t g_slow = getenv("PCRUN_SLOW") ? strtoull(getenv("PCRUN_SLOW"), nullptr, 10) : 1;
static uint64_t GameNs() { return HostNs() / g_slow; }

static void Say(const char* format, ...) __attribute__((format(printf, 1, 2)));
static void Say(const char* format, ...) {
    char line[700];
    int n = snprintf(line, sizeof line, "[pc %8.2f] ", double(HostNs() - g_startNs) / 1e9);
    va_list args;
    va_start(args, format);
    n += vsnprintf(line + n, sizeof line - size_t(n) - 2, format, args);
    va_end(args);
    if (n > int(sizeof line) - 2) n = int(sizeof line) - 2;
    line[n++] = '\n';
    if (write(2, line, size_t(n)) < 0) {}
}

[[noreturn]] static void Die(const char* why) {
    Say("GAGAL: %s (errno %d)", why, errno);
    _exit(4);
}

// --------------------------------------------------------------- the image

static uintptr_t g_base, g_size;  // the ELF in memory
struct Symbol {
    uintptr_t at;
    const char* name;
};
static std::vector<Symbol> g_symbols;  // sorted by address
static std::map<std::string, uintptr_t> g_byName;

static std::string Where(uintptr_t pc) {
    char text[400];
    if (pc < g_base || pc >= g_base + g_size) {
        snprintf(text, sizeof text, "0x%lx (di luar program)", (unsigned long)pc);
        return text;
    }
    auto it = std::upper_bound(g_symbols.begin(), g_symbols.end(), pc,
                               [](uintptr_t a, const Symbol& s) { return a < s.at; });
    if (it == g_symbols.begin()) return "+?";
    --it;
    snprintf(text, sizeof text, "+0x%lx %.300s+0x%lx", (unsigned long)(pc - g_base), it->name,
             (unsigned long)(pc - it->at));
    return text;
}

// --------------------------------------------------------------- memory

struct Region {
    uint64_t size;
    uint32_t type, perm;
};
static std::map<uint64_t, Region> g_regions;
static pthread_mutex_t g_regionLock = PTHREAD_MUTEX_INITIALIZER;

constexpr uint64_t kHeapAt = 0x640000000ull, kHeapSize = 3000ull << 20;
constexpr uint64_t kStackAt = 0x740000000ull, kStackSize = 1ull << 30;
constexpr uint64_t kAslrAt = 0x800000000ull, kAslrSize = 0x7F0000000ull;

static void AddRegion(uint64_t at, uint64_t size, uint32_t type, uint32_t perm) {
    pthread_mutex_lock(&g_regionLock);
    g_regions[at] = {size, type, perm};
    pthread_mutex_unlock(&g_regionLock);
}

static void* MapAt(uint64_t at, uint64_t size, int prot) {
    void* got = mmap(reinterpret_cast<void*>(at), size, prot,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (got != reinterpret_cast<void*>(at)) Die("mmap di alamat tetap");
    return got;
}

static Result H_svcQueryMemory(MemoryInfo* info, u32* page, u64 at) {
    *page = 0;
    memset(info, 0, sizeof *info);
    pthread_mutex_lock(&g_regionLock);
    auto next = g_regions.upper_bound(at);
    uint64_t from = 0, to = next == g_regions.end() ? 1ull << 39 : next->first;
    if (next != g_regions.begin()) {
        auto it = std::prev(next);
        from = it->first + it->second.size;
        if (at < from) {
            info->addr = it->first;
            info->size = it->second.size;
            info->type = it->second.type;
            info->perm = it->second.perm;
            pthread_mutex_unlock(&g_regionLock);
            return 0;
        }
    }
    info->addr = from;
    info->size = to - from;
    pthread_mutex_unlock(&g_regionLock);
    return 0;
}

static Result H_svcSetHeapSize(void** out, u64) {
    *out = reinterpret_cast<void*>(kHeapAt);
    return 0;
}
static int Prot(u32 perm) {
    return (perm & Perm_R ? PROT_READ : 0) | (perm & Perm_W ? PROT_WRITE : 0) | (perm & Perm_X ? PROT_EXEC : 0);
}
static Result H_svcSetMemoryPermission(void* at, u64 size, u32 perm) {
    return mprotect(at, size, Prot(perm)) == 0 ? 0 : 0xD401;
}
static Result H_svcSetMemoryAttribute(void*, u64, u32, u32) { return 0; }
// (the console moves the pages; nobody may touch the source meanwhile, so a
// copy each way is the same thing)
static Result H_svcMapMemory(void* to, void* from, u64 size) {
    MapAt(uint64_t(to), size, PROT_READ | PROT_WRITE);
    memcpy(to, from, size);
    AddRegion(uint64_t(to), size, MemType_MappedMemory, Perm_Rw);
    return 0;
}
static Result H_svcUnmapMemory(void* to, void* from, u64 size) {
    memcpy(from, to, size);
    pthread_mutex_lock(&g_regionLock);
    g_regions.erase(uint64_t(to));
    pthread_mutex_unlock(&g_regionLock);
    munmap(to, size);
    return 0;
}

static uint64_t ResidentBytes() {
    unsigned long pages = 0, resident = 0;
    if (FILE* f = fopen("/proc/self/statm", "r")) {
        if (fscanf(f, "%lu %lu", &pages, &resident) != 2) resident = 0;
        fclose(f);
    }
    return uint64_t(resident) * 4096;
}

static Result H_svcGetInfo(u64* out, u32 id, Handle, u64 sub) {
    switch (id) {
        case InfoType_CoreMask: *out = 0x7; return 0;
        case InfoType_PriorityMask: *out = ~0ull; return 0;
        case InfoType_AliasRegionAddress: *out = 0x600000000ull; return 0;
        case InfoType_AliasRegionSize: *out = 0x10000000ull; return 0;
        case InfoType_HeapRegionAddress: *out = kHeapAt; return 0;
        case InfoType_HeapRegionSize: *out = kHeapSize; return 0;
        case InfoType_TotalMemorySize: *out = kHeapSize + g_size + (64ull << 20); return 0;
        case InfoType_UsedMemorySize: *out = kHeapSize + g_size + (4ull << 20); return 0;
        case InfoType_DebuggerAttached: *out = 0; return 0;
        case InfoType_RandomEntropy: *out = 0x9E3779B97F4A7C15ull * (sub + 1); return 0;
        case InfoType_AslrRegionAddress: *out = kAslrAt; return 0;
        case InfoType_AslrRegionSize: *out = kAslrSize; return 0;
        case InfoType_StackRegionAddress: *out = kStackAt; return 0;
        case InfoType_StackRegionSize: *out = kStackSize; return 0;
        default: *out = 0; return 0xF001;
    }
}

// --------------------------------------------------------------- threads

struct Waiting {  // a thread asleep in the kernel
    uint32_t* tag = nullptr;
    uint32_t* key = nullptr;
    bool woken = false;
};
struct HosThread {
    Handle handle = 0;
    void* entry = nullptr;
    void* arg = nullptr;
    void* stackTop = nullptr;
    int priority = 0x2C, core = 0;
    pthread_t host{};
    pthread_cond_t wake;
    Waiting waiting;
    uint64_t order = 0;
    bool started = false, done = false;
    jmp_buf leave;
    alignas(16) uint8_t tls[0x200] = {};
};
static __thread void* t_hosTls;  // read by the patched `mrs xN, tpidrro_el0`
static __thread HosThread* t_self;
static std::atomic<pthread_t> g_gameThread{};
static pthread_mutex_t g_kernel = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_threadDone = PTHREAD_COND_INITIALIZER;
static std::vector<HosThread*> g_threads;
static uint64_t g_order;
constexpr Handle kFirstHandle = 0x1000;
constexpr uint32_t kHasListeners = 0x40000000;

static HosThread* NewThread() {
    HosThread* t = new HosThread;
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&t->wake, &attr);
    pthread_mutex_lock(&g_kernel);
    t->handle = kFirstHandle + Handle(g_threads.size());
    g_threads.push_back(t);
    pthread_mutex_unlock(&g_kernel);
    return t;
}
static HosThread* FindThread(Handle h) {
    if (h == CUR_THREAD_HANDLE) return t_self;
    return h >= kFirstHandle && h - kFirstHandle < g_threads.size() ? g_threads[h - kFirstHandle] : nullptr;
}

extern "C" [[noreturn]] void EnterOn(void* stackTop, void* entry, uint64_t a0, uint64_t a1);
extern "C" [[noreturn]] void ProgramReturned(uint64_t rc);
asm(R"(
    .text
    .global EnterOn
EnterOn:
    mov sp, x0
    mov x16, x1
    mov x0, x2
    mov x1, x3
    mov x29, xzr
    blr x16
    bl ProgramReturned
    brk #1
)");
static std::atomic<bool> g_quit{false};
extern "C" [[noreturn]] void ProgramReturned(uint64_t rc) {
    Say("program selesai sendiri, rc=0x%lx", (unsigned long)rc);
    SayGpuLeft();
    _exit(rc == 0 ? 0 : 5);
}

static void SignalStack() {
    stack_t s{};
    s.ss_size = 256 << 10;
    s.ss_sp = malloc(s.ss_size);
    sigaltstack(&s, nullptr);
}

static void* HostThread(void* p) {
    HosThread* t = static_cast<HosThread*>(p);
    t_self = t;
    t_hosTls = t->tls;
    SignalStack();
    if (setjmp(t->leave) == 0) EnterOn(t->stackTop, t->entry, uint64_t(t->arg), 0);
    pthread_mutex_lock(&g_kernel);
    t->done = true;
    pthread_cond_broadcast(&g_threadDone);
    pthread_mutex_unlock(&g_kernel);
    return nullptr;
}

static Result H_svcCreateThread(Handle* out, void* entry, void* arg, void* top, int priority, int core) {
    HosThread* t = NewThread();
    t->entry = entry;
    t->arg = arg;
    t->stackTop = top;
    t->priority = priority;
    t->core = core < 0 ? 0 : core;
    *out = t->handle;
    return 0;
}
static Result H_svcStartThread(Handle h) {
    HosThread* t = FindThread(h);
    if (t == nullptr || t->started) return 0xE401;
    t->started = true;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 << 10);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t->host, &attr, HostThread, t) != 0) Die("pthread_create");
    return 0;
}
[[noreturn]] static void H_svcExitThread() { longjmp(t_self->leave, 1); }
static Result H_svcCloseHandle(Handle) { return 0; }
static Result H_svcResetSignal(Handle) { return 0xFA01; }
static void H_svcSleepThread(s64 ns) {
    if (ns <= 0) {
        sched_yield();
        return;
    }
    ns *= s64(g_slow);
    timespec t{time_t(ns / 1000000000), long(ns % 1000000000)};
    clock_nanosleep(CLOCK_MONOTONIC, 0, &t, nullptr);
}
static Result H_svcSetThreadPriority(Handle h, u32 priority) {
    if (HosThread* t = FindThread(h)) t->priority = int(priority);
    return 0;
}
static Result H_svcSetThreadCoreMask(Handle h, s32 core, u32) {
    if (HosThread* t = FindThread(h)) {
        if (core >= 0) t->core = core;
    }
    return 0;
}
static u32 H_svcGetCurrentProcessorNumber() { return u32(t_self->core); }

static timespec Deadline(uint64_t ns) {
    const uint64_t at = HostNs() + std::min<uint64_t>(ns, 1000000000ull * 86400 * 365) * g_slow;
    return {time_t(at / 1000000000), long(at % 1000000000)};
}

static Result H_svcWaitSynchronization(s32* index, const Handle* handles, s32 count, u64 timeout) {
    const uint64_t until = timeout == ~0ull ? ~0ull : HostNs() + timeout * g_slow;
    pthread_mutex_lock(&g_kernel);
    for (;;) {
        bool any = false;
        for (s32 i = 0; i < count; ++i) {
            HosThread* t = FindThread(handles[i]);
            if (t == nullptr) continue;
            any = true;
            if (t->done) {
                *index = i;
                pthread_mutex_unlock(&g_kernel);
                return 0;
            }
        }
        if (!any) {
            pthread_mutex_unlock(&g_kernel);
            return 0xE401;
        }
        if (HostNs() >= until) {
            pthread_mutex_unlock(&g_kernel);
            return 0xEA01;
        }
        timespec at;  // (g_threadDone runs on the realtime clock; short steps do)
        clock_gettime(CLOCK_REALTIME, &at);
        at.tv_nsec += 20000000;
        if (at.tv_nsec >= 1000000000) {
            at.tv_nsec -= 1000000000;
            ++at.tv_sec;
        }
        pthread_cond_timedwait(&g_threadDone, &g_kernel, &at);
    }
}

// (g_kernel held) the first in line: best priority, then longest asleep
template <class Match>
static HosThread* FirstWaiter(Match match, bool* more) {
    HosThread* best = nullptr;
    int count = 0;
    for (HosThread* t : g_threads) {
        if (t->done || !match(t->waiting)) continue;
        ++count;
        if (best == nullptr || t->priority < best->priority ||
            (t->priority == best->priority && t->order < best->order))
            best = t;
    }
    *more = count > 1;
    return best;
}
static void WakeLocked(HosThread* t) {
    t->waiting = {};
    t->waiting.woken = true;
    pthread_cond_signal(&t->wake);
}
static void UnlockLocked(uint32_t* tag) {
    bool more = false;
    HosThread* next = FirstWaiter([&](const Waiting& w) { return w.tag == tag && w.key == nullptr; }, &more);
    if (next == nullptr) {
        __atomic_store_n(tag, 0u, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(tag, next->handle | (more ? kHasListeners : 0u), __ATOMIC_RELEASE);
    WakeLocked(next);
}
static Result H_svcArbitrateLock(u32 owner, u32* tag, u32 self) {
    pthread_mutex_lock(&g_kernel);
    if (__atomic_load_n(tag, __ATOMIC_ACQUIRE) != (owner | kHasListeners)) {
        pthread_mutex_unlock(&g_kernel);
        return 0;
    }
    (void)self;
    HosThread* me = t_self;
    me->waiting = {tag, nullptr, false};
    me->order = ++g_order;
    while (!me->waiting.woken) pthread_cond_wait(&me->wake, &g_kernel);
    pthread_mutex_unlock(&g_kernel);
    return 0;
}
static Result H_svcArbitrateUnlock(u32* tag) {
    pthread_mutex_lock(&g_kernel);
    UnlockLocked(tag);
    pthread_mutex_unlock(&g_kernel);
    return 0;
}
static bool AnyOnKeyLocked(uint32_t* key) {
    for (HosThread* t : g_threads)
        if (!t->done && t->waiting.key == key) return true;
    return false;
}
static Result H_svcWaitProcessWideKeyAtomic(u32* tag, u32* key, u32, u64 timeout) {
    HosThread* me = t_self;
    pthread_mutex_lock(&g_kernel);
    me->waiting = {tag, key, false};
    me->order = ++g_order;
    __atomic_store_n(key, 1u, __ATOMIC_RELEASE);
    UnlockLocked(tag);
    const timespec until = Deadline(timeout == ~0ull ? ~0ull >> 1 : timeout);
    while (!me->waiting.woken) {
        const int rc = pthread_cond_timedwait(&me->wake, &g_kernel, &until);
        if (rc == ETIMEDOUT && !me->waiting.woken && me->waiting.key != nullptr) {
            me->waiting = {};
            if (!AnyOnKeyLocked(key)) __atomic_store_n(key, 0u, __ATOMIC_RELEASE);
            pthread_mutex_unlock(&g_kernel);
            return 0xEA01;
        }
    }
    pthread_mutex_unlock(&g_kernel);
    return 0;
}
static void H_svcSignalProcessWideKey(u32* key, s32 count) {
    pthread_mutex_lock(&g_kernel);
    for (s32 i = 0; count <= 0 || i < count; ++i) {
        bool more = false;
        HosThread* t = FirstWaiter([&](const Waiting& w) { return w.key == key; }, &more);
        if (t == nullptr) break;
        // The mutex for it: free, so it is its own now; or held, and it queues.
        uint32_t* tag = t->waiting.tag;
        uint32_t held = __atomic_load_n(tag, __ATOMIC_ACQUIRE);
        for (;;) {
            const uint32_t want = held == 0 ? t->handle : held | kHasListeners;
            if (__atomic_compare_exchange_n(tag, &held, want, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) break;
        }
        if (held == 0) {
            WakeLocked(t);
        } else {
            t->waiting.key = nullptr;
        }
    }
    if (!AnyOnKeyLocked(key)) __atomic_store_n(key, 0u, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_kernel);
}

static void PrintThreads();
static void PrintFrames(uintptr_t pc, uintptr_t lr, uintptr_t fp) {
    Say("  pc %s", Where(pc).c_str());
    Say("  lr %s", Where(lr).c_str());
    for (int i = 0; i < 24 && fp != 0 && (fp & 15) == 0; ++i) {
        // (mincore: an unmapped frame must not fault in here again)
        unsigned char seen;
        if (mincore(reinterpret_cast<void*>(fp & ~4095ull), 4096, &seen) != 0) break;
        const uintptr_t* record = reinterpret_cast<const uintptr_t*>(fp);
        Say("  %2d %s", i, Where(record[1]).c_str());
        if (record[0] <= fp) break;
        fp = record[0];
    }
}
static Result H_svcBreak(u32 reason, uintptr_t address, uintptr_t size) {
    Say("RUSAK: svcBreak alasan=0x%x 0x%lx 0x%lx, thread %d", reason, (unsigned long)address, (unsigned long)size,
        t_self ? int(t_self->handle - kFirstHandle) : -1);
    PrintFrames(uintptr_t(__builtin_return_address(0)), 0, uintptr_t(__builtin_frame_address(0)));
    _exit(3);
}
[[noreturn]] static void H_svcExitProcess() {
    Say("svcExitProcess");
    _exit(0);
}
static void OnFault(int sig, siginfo_t* info, void* p) {
    auto* u = static_cast<ucontext_t*>(p);
    static std::atomic<bool> once{false};
    if (once.exchange(true)) {
        for (;;) pause();
    }
    Say("RUSAK: sinyal %d di alamat 0x%lx, thread %d", sig, (unsigned long)info->si_addr,
        t_self ? int(t_self->handle - kFirstHandle) : -1);
    PrintFrames(u->uc_mcontext.pc, u->uc_mcontext.regs[30], u->uc_mcontext.regs[29]);
    for (int i = 0; i < 31; i += 4)
        Say("  x%-2d %016llx %016llx %016llx %016llx", i, u->uc_mcontext.regs[i], u->uc_mcontext.regs[i + 1],
            u->uc_mcontext.regs[i + 2], i + 3 < 31 ? u->uc_mcontext.regs[i + 3] : 0ull);
    _exit(3);
}

// SIGUSR1: where a thread is (for hangs)
static void OnWhere(int, siginfo_t*, void* p) {
    auto* u = static_cast<ucontext_t*>(p);
    Say("thread %d prio 0x%x:", t_self ? int(t_self->handle - kFirstHandle) : -1, t_self ? t_self->priority : 0);
    PrintFrames(u->uc_mcontext.pc, u->uc_mcontext.regs[30], u->uc_mcontext.regs[29]);
}
static void PrintThreads() {
    for (size_t i = 0; i < g_threads.size(); ++i) {
        HosThread* t = g_threads[i];
        if (!t->started || t->done) continue;
        Say("thread %zu (prio 0x%x): kunci %p = 0x%x, kondisi %p", i, unsigned(t->priority), (void*)t->waiting.tag,
            t->waiting.tag ? *t->waiting.tag : 0u, (void*)t->waiting.key);
        pthread_kill(t->host, SIGUSR1);
        usleep(100000);
    }
}

// Any service reached all the same answers with an error, once each in the log.
static Result H_svcSendSyncRequest(Handle h) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 12) Say("layanan tanpa pengganti (handle 0x%x), dari %s", h,
                                    Where(uintptr_t(__builtin_return_address(0))).c_str());
    return 0xE401;
}
static Result H_NotHere() { return 0xE401; }
static Result H_Ok() { return 0; }

// --------------------------------------------------------------- time

struct Spec {
    int64_t sec, nsec;
};
static int H_clock_gettime(int clock, Spec* out) {
    static const uint64_t dayNs = [] {
        timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec) - GameNs();
    }();
    const uint64_t now = GameNs() + (clock == 1 ? dayNs : 0);
    *out = {int64_t(now / 1000000000), int64_t(now % 1000000000)};
    return 0;
}
static int H_gettod(void*, Spec* out, void* zone) {
    Spec t;
    H_clock_gettime(1, &t);
    if (out) *out = {t.sec, t.nsec / 1000};
    if (zone) memset(zone, 0, 8);
    return 0;
}

// --------------------------------------------------------------- SD card

static std::string g_sd;
static std::atomic<uint64_t> g_readBytes, g_writtenBytes, g_opened;
constexpr Result kNotFound = 0x202, kExists = 0x402, kFsOther = 0x7D402;

static std::string Host(const char* path) { return g_sd + (path[0] == '/' ? "" : "/") + path; }
static Result FsError() {
    return errno == ENOENT || errno == ENOTDIR ? kNotFound
           : errno == EEXIST || errno == ENOTEMPTY ? kExists : kFsOther;
}
static Result H_fsOpenSdCardFileSystem(FsFileSystem* out) {
    memset(out, 0, sizeof *out);
    out->s.session = 0x7001;
    return 0;
}
// Saat runtime menulis laporan crash: fungsi mana saja yang ada di tumpukan thread yang crash.
static void JejakCrash() {
    static std::atomic<int> kali{0};
    if (kali.fetch_add(1) >= 6) return;
    const int fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    uintptr_t at = reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) & ~7ull;
    static uintptr_t page[512];
    int shown = 0;
    std::string lalu;
    Say("JEJAK CRASH (thread %p, %s)", static_cast<void*>(t_self), pthread_equal(pthread_self(), g_gameThread) ? "game" : "lain");
    for (int k = 0; k < 24 && shown < 90; ++k, at += sizeof page) {
        const ssize_t n = pread(fd, page, sizeof page, off_t(at));
        for (ssize_t i = 0; i < n / 8 && shown < 90; ++i) {
            if (page[i] <= g_base || page[i] >= g_base + g_size) continue;
            const std::string w = Where(page[i]);
            const size_t sp = w.find(' ');
            if (sp == std::string::npos) continue;
            const std::string f = w.substr(sp + 1, 110);
            if (f == lalu || f.compare(0, 5, "_fini") == 0) continue;
            lalu = f;
            Say("  jejak %s", f.c_str());
            ++shown;
        }
        if (n < ssize_t(sizeof page)) break;
    }
    close(fd);
}
// Dipanggil di awal __cxa_throw (tumpukan masih utuh): catat pelemparan karena alamat memori salah.
static void CatatLempar(void*, const uintptr_t* type) {
    const char* name = type ? reinterpret_cast<const char*>(type[1]) : nullptr;
    if (name && strstr(name, "AccessViolation")) JejakCrash();
}
static Result H_fsFsCreateFile(FsFileSystem*, const char* path, s64 size, u32) {
    if (strstr(path, "crash_")) JejakCrash();
    const int fd = open(Host(path).c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0) return FsError();
    const Result rc = size > 0 && ftruncate(fd, size) != 0 ? kFsOther : 0;
    close(fd);
    return rc;
}
static Result H_fsFsDeleteFile(FsFileSystem*, const char* path) {
    return unlink(Host(path).c_str()) == 0 ? 0 : FsError();
}
static Result H_fsFsCreateDirectory(FsFileSystem*, const char* path) {
    return mkdir(Host(path).c_str(), 0755) == 0 ? 0 : FsError();
}
static Result H_fsFsDeleteDirectory(FsFileSystem*, const char* path) {
    return rmdir(Host(path).c_str()) == 0 ? 0 : FsError();
}
static Result H_fsFsRename(FsFileSystem*, const char* from, const char* to) {
    if (access(Host(to).c_str(), F_OK) == 0) return kExists;  // (the console does not replace)
    return rename(Host(from).c_str(), Host(to).c_str()) == 0 ? 0 : FsError();
}
static Result H_fsFsGetEntryType(FsFileSystem*, const char* path, FsDirEntryType* out) {
    struct stat s;
    if (stat(Host(path).c_str(), &s) != 0) return FsError();
    *out = S_ISDIR(s.st_mode) ? FsDirEntryType_Dir : FsDirEntryType_File;
    return 0;
}
static void AdaOpen(int fd, const std::string& host);
static Result H_fsFsOpenFile(FsFileSystem*, const char* path, u32 mode, FsFile* out) {
    struct stat s;
    const std::string host = Host(path);
    if (stat(host.c_str(), &s) != 0) return FsError();
    if (S_ISDIR(s.st_mode)) return kNotFound;
    const int fd = open(host.c_str(), (mode & FsOpenMode_Write ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (fd < 0) return FsError();
    memset(out, 0, sizeof *out);
    out->s.session = Handle(fd);
    AdaOpen(int(out->s.session), host);
    g_opened.fetch_add(1);
    static const bool trace = getenv("PCRUN_FILES") != nullptr;
    if (trace) Say("buka %s", path);
    return 0;
}
// Data uji hanya sebagian (game/ada.txt): baca di luar rentang itu menghasilkan nol, jadi dilaporkan.
static std::map<int, std::string> g_discFd;
static std::map<std::string, std::vector<std::pair<uint64_t, uint64_t>>> g_ada;
static pthread_mutex_t g_adaLock = PTHREAD_MUTEX_INITIALIZER;
static void AdaOpen(int fd, const std::string& host) {
    const size_t p = host.find("/game/files/");
    pthread_mutex_lock(&g_adaLock);
    static bool loaded = false;
    if (p != std::string::npos && !loaded) {
        loaded = true;
        if (FILE* h = fopen((host.substr(0, p) + "/game/ada.txt").c_str(), "r")) {
            char line[512];
            while (fgets(line, sizeof line, h)) {
                char* a = strchr(line, '\t');
                if (!a) continue;
                *a = 0;
                char* e;
                const uint64_t o = strtoull(a + 1, &e, 10), n = strtoull(e, nullptr, 10);
                auto& v = g_ada[line];
                if (!v.empty() && o <= v.back().second) v.back().second = std::max(v.back().second, o + n);
                else v.push_back({o, o + n});
            }
            fclose(h);
        }
    }
    if (p != std::string::npos) g_discFd[fd] = host.substr(p + 12);
    else g_discFd.erase(fd);
    pthread_mutex_unlock(&g_adaLock);
}
static void AdaRead(int fd, uint64_t at, uint64_t n) {
    pthread_mutex_lock(&g_adaLock);
    auto it = g_discFd.find(fd);
    if (it != g_discFd.end() && !g_ada.empty()) {
        bool have = false;
        auto r = g_ada.find(it->second);
        if (r != g_ada.end())
            for (const auto& x : r->second) have |= at >= x.first && at < x.second;
        static const std::string arsip = "grp.bin scn.bin scn_sh.bin ui.bin mcb1.bln";   // dilaporkan sebagai GANTI / PAKET-KOSONG
        static std::set<std::string> sudah;   // sekali per berkas
        if (!have && arsip.find(it->second) == std::string::npos && sudah.insert(it->second).second) Say("DATA-KOSONG %s offset=%llu panjang=%llu", it->second.c_str(), (unsigned long long)at, (unsigned long long)n);
    }
    pthread_mutex_unlock(&g_adaLock);
}
// game/ganti.txt (tools/susun_uji.py): berkas arsip yang tidak ada di data uji -> berkas sejenis yang ada.
struct Ganti { uint64_t size, from, fromSize; int index, by; bool said; int64_t kosong; };
static void Pengganti(int fd, uint64_t at, char* to, uint64_t size) {
    static std::map<std::string, std::map<uint64_t, Ganti>> tabel;
    static bool loaded = false;
    pthread_mutex_lock(&g_adaLock);
    auto it = g_discFd.find(fd);
    if (it != g_discFd.end()) {
        if (!loaded) {
            loaded = true;
            char self[512] = {}, link[64];
            snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
            if (readlink(link, self, sizeof self - 1) > 0) {
                const std::string host = self;
                const size_t p = host.find("/game/files/");
                if (p != std::string::npos)
                    if (FILE* h = fopen((host.substr(0, p) + "/game/ganti.txt").c_str(), "r")) {
                        char name[128];
                        long long o, z, a, n;
                        int i, j;
                        while (fscanf(h, "%127s %lld %lld %lld %lld %d %d", name, &o, &z, &a, &n, &i, &j) == 7)
                            tabel[name][o] = {uint64_t(z), uint64_t(a < 0 ? 0 : a), uint64_t(n), i, j, false, a < 0};
                        fclose(h);
                    }
            }
        }
        auto t = tabel.find(it->second);
        if (t != tabel.end()) {
            auto e = t->second.upper_bound(at);
            if (e != t->second.begin()) --e;
            for (; e != t->second.end() && e->first < at + size; ++e) {
                Ganti& g = e->second;
                const uint64_t o = e->first;
                if (o + g.size <= at) continue;
                if (g.kosong) {   // paket kosong: hanya penanda akhir
                    static const unsigned char akhir[4] = {0xFF, 0x7F, 0, 0};
                    for (uint64_t k = 0; k < 4; ++k)
                        if (o + k >= at && o + k < at + size) to[o + k - at] = char(akhir[k]);
                } else {
                    const uint64_t b = std::max(o, at), z = std::min(o + g.fromSize, at + size);
                    if (b < z) (void)!pread(fd, to + (b - at), z - b, off_t(g.from + (b - o)));
                }
                if (!g.said) {
                    g.said = true;
                    if (g.kosong) Say("PAKET-KOSONG %x", g.index);
                    else Say("GANTI %s %d <- %d (%llu byte)", it->second.c_str(), g.index, g.by, (unsigned long long)g.size);
                }
            }
        }
    }
    pthread_mutex_unlock(&g_adaLock);
}
static Result H_fsFileRead(FsFile* f, s64 at, void* to, u64 size, u32, u64* got) {
    AdaRead(int(f->s.session), uint64_t(at), size);
    uint64_t done = 0;
    while (done < size) {
        const ssize_t n = pread(int(f->s.session), static_cast<char*>(to) + done, size - done, at + s64(done));
        if (n < 0) return kFsOther;
        if (n == 0) break;
        done += uint64_t(n);
    }
    Pengganti(int(f->s.session), uint64_t(at), static_cast<char*>(to), done);
    g_readBytes.fetch_add(done);
    *got = done;
    return 0;
}
static Result H_fsFileWrite(FsFile* f, s64 at, const void* from, u64 size, u32) {
    if (pwrite(int(f->s.session), from, size, at) != ssize_t(size)) return kFsOther;
    g_writtenBytes.fetch_add(size);
    return 0;
}
static Result H_fsFileFlush(FsFile*) { return 0; }
static Result H_fsFileSetSize(FsFile* f, s64 size) { return ftruncate(int(f->s.session), size) == 0 ? 0 : kFsOther; }
static Result H_fsFileGetSize(FsFile* f, s64* out) {
    struct stat s;
    if (fstat(int(f->s.session), &s) != 0) return kFsOther;
    *out = s.st_size;
    return 0;
}
static void H_fsFileClose(FsFile* f) { close(int(f->s.session)); }
static Result H_fsFsGetSpace(FsFileSystem*, const char*, s64* out) {
    *out = 32ll << 30;
    return 0;
}
static Result H_fsFsGetTime(FsFileSystem*, const char* path, FsTimeStampRaw* out) {
    struct stat s;
    if (stat(Host(path).c_str(), &s) != 0) return FsError();
    memset(out, 0, sizeof *out);
    out->created = out->modified = out->accessed = u64(s.st_mtime);
    out->is_valid = 1;
    return 0;
}
struct OpenDir {
    std::vector<FsDirectoryEntry> entries;
    size_t next = 0;
};
static std::vector<OpenDir*> g_dirs;
static pthread_mutex_t g_dirLock = PTHREAD_MUTEX_INITIALIZER;
static Result H_fsFsOpenDirectory(FsFileSystem*, const char* path, u32 mode, FsDir* out) {
    const std::string host = Host(path);
    DIR* d = opendir(host.c_str());
    if (d == nullptr) return FsError();
    OpenDir* dir = new OpenDir;
    while (dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat s;
        if (stat((host + "/" + e->d_name).c_str(), &s) != 0) continue;
        const bool folder = S_ISDIR(s.st_mode);
        if (!(mode & (folder ? FsDirOpenMode_ReadDirs : FsDirOpenMode_ReadFiles))) continue;
        FsDirectoryEntry entry{};
        snprintf(entry.name, sizeof entry.name, "%s", e->d_name);
        entry.type = folder ? FsDirEntryType_Dir : FsDirEntryType_File;
        entry.file_size = folder ? 0 : s.st_size;
        dir->entries.push_back(entry);
    }
    closedir(d);
    pthread_mutex_lock(&g_dirLock);
    g_dirs.push_back(dir);
    memset(out, 0, sizeof *out);
    out->s.session = Handle(g_dirs.size());
    pthread_mutex_unlock(&g_dirLock);
    return 0;
}
static OpenDir* DirOf(FsDir* d) {
    pthread_mutex_lock(&g_dirLock);
    OpenDir* dir = g_dirs[d->s.session - 1];
    pthread_mutex_unlock(&g_dirLock);
    return dir;
}
static Result H_fsDirRead(FsDir* d, s64* count, size_t max, FsDirectoryEntry* out) {
    OpenDir* dir = DirOf(d);
    size_t n = 0;
    while (n < max && dir->next < dir->entries.size()) out[n++] = dir->entries[dir->next++];
    *count = s64(n);
    return 0;
}
static void H_fsDirClose(FsDir* d) { std::vector<FsDirectoryEntry>().swap(DirOf(d)->entries); }

// --------------------------------------------------------------- GPU driver, window

static std::atomic<uint64_t> g_gpuEntries, g_gpuWords, g_kicks;
// frame yang ditampilkan, dihitung renderer sendiri (renderer/dkvk_switch.cpp)
static volatile uint32_t* g_tampil;
static volatile int* g_lukis;
static volatile char* g_potret;
static uint64_t Tampil() { return g_tampil ? *g_tampil : 0; }
static std::atomic<uint32_t> g_nextMap{1};
static std::atomic<uint64_t> g_nextIova{0x500000000ull};
static nvioctl_gpu_characteristics g_gpu;
static nvioctl_zcull_info g_zcull;

struct Mapped {
    void* cpu;
    uint64_t size;
};
static std::map<uint32_t, Mapped> g_maps;
static std::map<uint64_t, Mapped> g_gpuSpace;
static pthread_mutex_t g_gpuLock = PTHREAD_MUTEX_INITIALIZER;

static const nvioctl_gpu_characteristics* H_nvGpuGetCharacteristics() {
    g_gpu.arch = 0x120;  // GM20B
    g_gpu.impl = 0xB;
    g_gpu.rev = 0xA1;
    g_gpu.num_gpc = 1;
    g_gpu.L2_cache_size = 0x40000;
    g_gpu.num_tpc_per_gpc = 2;
    g_gpu.big_page_size = 0x20000;
    g_gpu.gpc_mask = 1;
    g_gpu.max_tex_per_tpc = 1;
    g_gpu.sm_arch_warp_count = 0x80;
    g_gpu.sm_arch_sm_version = 0x503;
    g_gpu.sm_arch_spa_version = 0x503;
    return &g_gpu;
}
static u32 H_nvGpuGetZcullCtxSize() { return 0x10000; }
static const nvioctl_zcull_info* H_nvGpuGetZcullInfo() {
    g_zcull.width_align_pixels = 0x20;
    g_zcull.height_align_pixels = 0x20;
    g_zcull.pixel_squares_by_aliquots = 0x400;
    g_zcull.aliquot_total = 0x800;
    g_zcull.region_byte_multiplier = 0x20;
    g_zcull.region_header_size = 0x20;
    g_zcull.subregion_header_size = 0xC0;
    g_zcull.subregion_width_align_pixels = 0x20;
    g_zcull.subregion_height_align_pixels = 0x40;
    g_zcull.subregion_count = 0x10;
    return &g_zcull;
}
static Result H_nvMapCreate(NvMap* m, void* cpu, u32 size, u32, NvKind kind, bool cached) {
    memset(m, 0, sizeof *m);
    m->handle = m->id = g_nextMap.fetch_add(1);
    m->size = size;
    m->cpu_addr = cpu;
    m->kind = kind;
    m->has_init = true;
    m->is_cpu_cacheable = cached;
    pthread_mutex_lock(&g_gpuLock);
    g_maps[m->handle] = {cpu, size};
    pthread_mutex_unlock(&g_gpuLock);
    return 0;
}
static void H_nvMapClose(NvMap* m) { m->has_init = false; }
static Result H_nvAddressSpaceCreate(NvAddressSpace* a, u32 page) {
    *a = {};
    a->page_size = page;
    a->has_init = true;
    return 0;
}
static Result H_nvAddressSpaceAlloc(NvAddressSpace*, bool, u64 size, iova_t* out) {
    *out = g_nextIova.fetch_add((size + 0x3FFFF) & ~0x1FFFFull);
    return 0;
}
static Result MapGpu(u32 handle, uint64_t at) {
    pthread_mutex_lock(&g_gpuLock);
    const Mapped m = g_maps[handle];
    g_gpuSpace[at] = m;
    pthread_mutex_unlock(&g_gpuLock);
    return m.size == 0 ? 0xE401 : 0;
}
static Result H_nvAddressSpaceMap(NvAddressSpace* a, u32 handle, bool, NvKind, iova_t* out) {
    pthread_mutex_lock(&g_gpuLock);
    const uint64_t size = g_maps[handle].size;
    pthread_mutex_unlock(&g_gpuLock);
    H_nvAddressSpaceAlloc(a, false, size, out);
    return MapGpu(handle, *out);
}
static Result H_nvAddressSpaceMapFixed(NvAddressSpace*, u32 handle, bool, NvKind, iova_t at) { return MapGpu(handle, at); }
static Result H_nvAddressSpaceUnmap(NvAddressSpace*, iova_t at) {
    pthread_mutex_lock(&g_gpuLock);
    g_gpuSpace.erase(at);
    pthread_mutex_unlock(&g_gpuLock);
    return 0;
}
// (g_gpuLock held) GPU address to ours; null when it is not mapped there
static char* GpuAt(uint64_t at, uint64_t size) {
    auto it = g_gpuSpace.upper_bound(at);
    if (it == g_gpuSpace.begin()) return nullptr;
    --it;
    if (it->second.cpu == nullptr || at + size > it->first + it->second.size) return nullptr;
    return static_cast<char*>(it->second.cpu) + (at - it->first);
}
static void GpuBad(const char* what, uint64_t a, uint64_t b) {
    static std::atomic<int> said{0};
    if (said.fetch_add(1) < 20) Say("RUSAK-GPU: %s: 0x%lx, %lu", what, (unsigned long)a, (unsigned long)b);
}
static std::atomic<int> g_channels{0};
static Result H_nvGpuChannelCreate(NvGpuChannel* c, NvAddressSpace*, NvChannelPriority) {
    // (run 17: a second device made in the middle of the game; the console
    // froze there, and here nobody said a word)
    if (g_channels.fetch_add(1) != 0) GpuBad("antrean GPU kedua dibuat selagi yang pertama dipakai", 0, uint64_t(g_channels));
    memset(c, 0, sizeof *c);
    c->base.has_init = true;
    c->fence.id = 7;
    return 0;
}
static std::atomic<uint64_t> g_draws;
// What the GPU would write back when it gets there: at once here. Everything
// else is only checked: that the list lies in memory mapped for the GPU and
// that every header in it is one (a list overwritten while in use is not).
static uint32_t g_method[8][0x2000];
static void GpuMethodLocked(uint32_t channel, uint32_t method, uint32_t value) {
    method &= 0x1FFF;
    uint32_t* m = g_method[channel];
    m[method] = value;
    if (method == 0x586 || method == 0x35D || method == 0x5F8) g_draws.fetch_add(1);  // vertex/index begin
    uint64_t at = 0;
    uint32_t payload = 0;
    bool wide = true;
    if (method == 7 && (value & 0x1F) == 2) {  // host semaphore release
        at = uint64_t(g_method[channel][4] & 0xFF) << 32 | m[5];
        payload = m[6];
        wide = (value & 1u << 24) == 0;
    } else if (method == 0x6C3) {  // the engines' report semaphore
        const uint32_t operation = value & 3;
        if (operation == 1 || operation == 3) return;  // (acquire, trap)
        at = uint64_t(m[0x6C0] & 0xFF) << 32 | m[0x6C1];
        payload = operation == 0 ? m[0x6C2] : 0;
        wide = (value & 1u << 28) == 0;
    } else {
        return;
    }
    char* to = GpuAt(at, wide ? 16 : 4);
    if (to == nullptr) {
        GpuBad("tanda ditulis di luar memori GPU", at, value);
        return;
    }
    if (wide) {
        const uint64_t ticks = GameNs() * 384 / 625;  // the GPU's 614.4 MHz timer
        memcpy(to + 8, &ticks, 8);
    }
    __atomic_store_n(reinterpret_cast<uint32_t*>(to), payload, __ATOMIC_RELEASE);
}
// An indexed draw (deko3d's macro: primitive, count, instances, first index,
// base vertex, base instance): its indices and every vertex they name must lie
// in the buffers bound, and the buffers in memory mapped for the GPU.
static std::atomic<uint64_t> g_indexed, g_indices;
// memory the GPU still has at the end (the way out through `quit` ends the
// process with everything mapped, v0.1.0 too: a number to compare, no fault)
static void SayGpuLeft() {
    pthread_mutex_lock(&g_gpuLock);
    size_t n = g_gpuSpace.size();
    uint64_t bytes = 0;
    for (auto& [at, m] : g_gpuSpace) bytes += m.size;
    pthread_mutex_unlock(&g_gpuLock);
    if (n != 0) Say("memori GPU: %zu blok (%.1f MB) masih terpasang saat keluar", n, double(bytes) / 1e6);
    else Say("memori GPU dilepas semua");
}
static void CheckIndexedLocked(const uint32_t* a) {
    const uint32_t* m = g_method[0];
    const uint64_t index = uint64_t(m[0x5F2] & 0xFF) << 32 | m[0x5F3];
    const uint32_t wide = m[0x5F6];  // 0: bytes, 1: 16 bits, 2: 32 bits
    const uint64_t vertex = uint64_t(m[0x701] & 0xFF) << 32 | m[0x702];
    const uint64_t last = uint64_t(m[0x7C0] & 0xFF) << 32 | m[0x7C1];  // (its last byte)
    const uint32_t stride = m[0x700] & 0xFFF, count = a[1];
    g_indexed.fetch_add(1);
    g_indices.fetch_add(count);
    if (g_indexed == 1 && getenv("PCRUN_MACROS"))
        Say("gambar pertama: %u %u %u %u %u %u, indeks 0x%lx jenis %u, vertex 0x%lx..0x%lx langkah %u", a[0], a[1], a[2], a[3], a[4], a[5],
            (unsigned long)index, wide, (unsigned long)vertex, (unsigned long)last, stride);
    if (wide != 2 || stride == 0) return;
    const uint32_t* at = reinterpret_cast<const uint32_t*>(GpuAt(index + uint64_t(a[3]) * 4, uint64_t(count) * 4));
    if (at == nullptr) {
        GpuBad("indeks di luar memori GPU", index, count);
        return;
    }
    if (last < vertex || GpuAt(vertex, last - vertex + 1) == nullptr) {
        GpuBad("vertex di luar memori GPU", vertex, last);
        return;
    }
    uint32_t highest = 0;
    for (uint32_t i = 0; i < count; ++i) highest = std::max(highest, at[i]);
    if (count != 0 && (uint64_t(highest) + a[4] + 1) * stride > last - vertex + 1)
        GpuBad("indeks melewati buffer vertex", highest, (last - vertex + 1) / stride);
}
static Result H_nvGpuChannelAppendEntry(NvGpuChannel*, iova_t at, size_t words, u32, u32) {
    g_gpuEntries.fetch_add(1);
    g_gpuWords.fetch_add(words);
    pthread_mutex_lock(&g_gpuLock);
    const uint32_t* p = reinterpret_cast<const uint32_t*>(GpuAt(at, words * 4));
    if (p == nullptr) {
        GpuBad("daftar perintah di luar memori GPU", at, words);
    } else {
        for (size_t i = 0; i < words;) {
            const uint32_t head = p[i++];
            const uint32_t kind = head >> 29, count = head >> 16 & 0x1FFF, channel = head >> 13 & 7, method = head & 0x1FFF;
            if (head == 0) continue;
            if (kind == 4) {
                GpuMethodLocked(channel, method, count);
                continue;
            }
            if ((kind != 1 && kind != 3 && kind != 5) || i + count > words) {
                GpuBad("kepala perintah tidak sah", head, i - 1);
                break;
            }
            for (uint32_t n = 0; n < count; ++n)
                GpuMethodLocked(channel, kind == 1 ? method + n : kind == 5 ? method + (n != 0) : method, p[i + n]);
            if (channel == 0 && method >= 0xE00) {
                static uint32_t seen[128][8];
                uint32_t& times = seen[(method - 0xE00) / 2 & 127][std::min(count, 7u)];
                static const bool dump = getenv("PCRUN_MACROS") != nullptr;
                if (dump && (times < 3 || times == 4000)) {
                    const uint32_t* m = g_method[0];
                    char text[200] = "";
                    for (uint32_t n = 0; n < std::min(count, 7u); ++n) snprintf(text + strlen(text), 24, " %x", p[i + n]);
                    Say("makro 0x%x jenis %u:%s | 5f2: %x %x %x %x %x | 700: %x %x %x %x | 7c0: %x %x", method, kind, text, m[0x5F2], m[0x5F3],
                        m[0x5F4], m[0x5F5], m[0x5F6], m[0x700], m[0x701], m[0x702], m[0x703], m[0x7C0], m[0x7C1]);
                }
                ++times;
                if (method == 0xE02 && count == 6) CheckIndexedLocked(p + i);  // (dkCmdBufDrawIndexed)
            }
            i += count;
        }
    }
    pthread_mutex_unlock(&g_gpuLock);
    return 0;
}
static Result H_nvGpuChannelKickoff(NvGpuChannel* c) {
    g_kicks.fetch_add(1);
    c->fence.value += c->fence_incr;
    c->fence_incr = 0;
    c->num_entries = 0;
    return 0;
}

// ---- Vulkan: driver perangkat lunak di server (lavapipe) lewat libvulkan
static void* H_dkvkAmbilFungsi(void* instance, const char* name) {
    static void* (*const get)(void*, const char*) = [] {
        void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (lib == nullptr) Die(dlerror());
        return reinterpret_cast<void* (*)(void*, const char*)>(dlsym(lib, "vkGetInstanceProcAddr"));
    }();
    return get(instance, name);
}
static const char* H_dkvkEkstensiPermukaan() { return "VK_EXT_headless_surface"; }
static uint64_t H_dkvkBuatPermukaan(void* instance, void*, void*) {
    struct { uint32_t type; const void* next; uint32_t flags; } info{1000256000, nullptr, 0};
    uint64_t surface = 0;
    const auto create = reinterpret_cast<int (*)(void*, const void*, const void*, uint64_t*)>(
        H_dkvkAmbilFungsi(instance, "vkCreateHeadlessSurfaceEXT"));
    const int rc = create ? create(instance, &info, nullptr, &surface) : -1;
    Say("permukaan tanpa layar: %d", rc);
    return surface;
}

static NWindow g_window;
static pthread_mutex_t g_windowLock = PTHREAD_MUTEX_INITIALIZER;
constexpr uint64_t kRetraceNs = 16666667;
static uint64_t g_freeAt[8], g_lastShown;
static int g_slots, g_queued = -1;

static NWindow* H_nwindowGetDefault() {
    g_window.magic = 0x444E574E;
    g_window.default_width = 1280;
    g_window.default_height = 720;
    g_window.cur_slot = -1;
    return &g_window;
}
static bool H_nwindowIsValid(NWindow*) { return true; }
static Result H_nwindowGetDimensions(NWindow*, u32* w, u32* h) {
    *w = 1280;
    *h = 720;
    return 0;
}
static Result H_nwindowConfigureBuffer(NWindow*, s32 slot, NvGraphicBuffer*) {
    g_slots = std::max(g_slots, slot + 1);
    return 0;
}
static Result H_nwindowReleaseBuffers(NWindow*) {
    g_slots = 0;
    g_queued = -1;
    memset(g_freeAt, 0, sizeof g_freeAt);
    return 0;
}
static Result H_nwindowDequeueBuffer(NWindow*, s32* out, NvMultiFence* fence) {
    int best = -1;
    pthread_mutex_lock(&g_windowLock);
    for (int i = 0; i < g_slots; ++i)
        if (i != g_queued && (best < 0 || g_freeAt[i] < g_freeAt[best])) best = i;
    if (best < 0) best = 0;
    const uint64_t at = g_freeAt[best], now = GameNs();
    pthread_mutex_unlock(&g_windowLock);
    if (at > now) H_svcSleepThread(s64(at - now));
    memset(fence, 0, sizeof *fence);
    *out = best;
    return 0;
}
static Result H_nwindowQueueBuffer(NWindow*, s32 slot, const NvMultiFence*) {
    pthread_mutex_lock(&g_windowLock);
    const uint64_t next = std::max(GameNs(), g_lastShown + 1) / kRetraceNs * kRetraceNs + kRetraceNs;
    if (g_queued >= 0) g_freeAt[g_queued] = next;
    g_queued = slot;
    g_lastShown = next;
    pthread_mutex_unlock(&g_windowLock);
    return 0;
}

// --------------------------------------------------------------- audio

struct Voice {
    int rate = 48000;
    std::vector<AudioDriverWaveBuf*> queue;
    uint64_t headSince = 0;
};
static Voice g_voices[24];
static pthread_mutex_t g_audioLock = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<uint64_t> g_audioSamples, g_audioLoud;

static void AudioLocked() {
    const uint64_t now = GameNs();
    for (Voice& v : g_voices) {
        while (!v.queue.empty()) {
            AudioDriverWaveBuf* w = v.queue.front();
            const uint64_t samples = uint64_t(std::max(0, w->end_sample_offset - w->start_sample_offset));
            const uint64_t lasts = samples * 1000000000ull / uint64_t(v.rate);
            w->state = AudioDriverWaveBufState_Playing;
            if (now < v.headSince + lasts) break;
            w->state = AudioDriverWaveBufState_Done;
            v.headSince += lasts;
            v.queue.erase(v.queue.begin());
        }
    }
}
static Result H_audrvUpdate(AudioDriver*) {
    pthread_mutex_lock(&g_audioLock);
    AudioLocked();
    pthread_mutex_unlock(&g_audioLock);
    return 0;
}
static bool H_audrvVoiceInit(AudioDriver*, int id, int, PcmFormat, int rate) {
    g_voices[id].rate = rate;
    return true;
}
static void H_audrvVoiceStop(AudioDriver*, int id) {
    pthread_mutex_lock(&g_audioLock);
    for (AudioDriverWaveBuf* w : g_voices[id].queue) w->state = AudioDriverWaveBufState_Done;
    g_voices[id].queue.clear();
    pthread_mutex_unlock(&g_audioLock);
}
static bool H_audrvVoiceIsPlaying(AudioDriver*, int) { return true; }
static bool H_audrvVoiceAddWaveBuf(AudioDriver*, int id, AudioDriverWaveBuf* w) {
    pthread_mutex_lock(&g_audioLock);
    Voice& v = g_voices[id];
    if (v.queue.empty()) v.headSince = GameNs();
    w->state = AudioDriverWaveBufState_Queued;
    v.queue.push_back(w);
    const uint64_t n = uint64_t(std::max(0, w->end_sample_offset - w->start_sample_offset));
    g_audioSamples.fetch_add(n);
    int peak = 0;
    for (uint64_t i = 0; i < n * 2 && i * 2 < w->size; i += 7)
        peak = std::max(peak, abs(int(w->data_pcm16[w->start_sample_offset * 2 + s64(i)])));
    if (peak > 64) g_audioLoud.fetch_add(n);
    pthread_mutex_unlock(&g_audioLock);
    return true;
}

// ------------------------------------- the start menu's screen and its audio
// (libnx's framebuffer and audout: the game itself uses deko3d and audren.)
// `screen FILE` among the key commands writes what is on it, as a PPM.
static uint8_t g_menuFrame[1280 * 720 * 4];
static std::atomic<uint64_t> g_menuFrames{0}, g_menuSamples{0};
static void* H_framebufferBegin(void*, u32* stride) {
    if (stride) *stride = 1280 * 4;
    return g_menuFrame;
}
static void H_framebufferEnd(void*) { g_menuFrames.fetch_add(1); }
static void SaveScreen(const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) return Say("tidak bisa menulis %s", path);
    fprintf(f, "P6\n1280 720\n255\n");
    for (size_t i = 0; i < 1280 * 720; ++i) fwrite(g_menuFrame + i * 4, 1, 3, f);
    fclose(f);
    Say("layar menu -> %s (%lu gambar, %lu sampel musik)", path, (unsigned long)g_menuFrames.load(),
        (unsigned long)g_menuSamples.load());
}
static std::deque<AudioOutBuffer*> g_outQueue;
static pthread_mutex_t g_outLock = PTHREAD_MUTEX_INITIALIZER;
static Result H_audoutAppendAudioOutBuffer(AudioOutBuffer* b) {
    pthread_mutex_lock(&g_outLock);
    g_outQueue.push_back(b);
    const auto* s = static_cast<const int16_t*>(b->buffer);
    for (size_t i = 0; i < b->data_size / 2; i += 2)
        if (abs(int(s[i])) > 64) g_menuSamples.fetch_add(1);
    pthread_mutex_unlock(&g_outLock);
    return 0;
}
static Result H_audoutWaitPlayFinish(AudioOutBuffer** released, u32* count, u64) {
    pthread_mutex_lock(&g_outLock);
    AudioOutBuffer* b = g_outQueue.empty() ? nullptr : g_outQueue.front();
    if (b) g_outQueue.pop_front();
    pthread_mutex_unlock(&g_outLock);
    usleep(b ? useconds_t(b->data_size / 4 * 1000000ull / 48000) : 100000);
    *released = b;
    *count = b ? 1 : 0;
    return 0;
}

// --------------------------------------------------------------- controllers

static std::atomic<uint64_t> g_buttons;
static std::atomic<int> g_stick[4];
static std::atomic<uint64_t> g_padReads;

static void H_padUpdate(PadState* pad) {
    g_padReads.fetch_add(1);
    pad->buttons_old = pad->buttons_cur;
    pad->buttons_cur = g_buttons.load();
    pad->sticks[0] = {g_stick[0].load(), g_stick[1].load()};
    pad->sticks[1] = {g_stick[2].load(), g_stick[3].load()};
    pad->active_id_mask = 1;
    pad->active_handheld = true;
    pad->style_set = HidNpadStyleTag_NpadHandheld;
    pad->attributes = HidNpadAttribute_IsConnected;
}
static size_t H_NoStates() { return 0; }
static bool H_appletMainLoop() { return !g_quit.load(); }
static AppletOperationMode H_appletGetOperationMode() { return AppletOperationMode_Handheld; }

static const std::pair<const char*, uint64_t> kButtons[] = {
    {"A", 1}, {"B", 2}, {"X", 4}, {"Y", 8}, {"L", 1 << 6}, {"R", 1 << 7}, {"ZL", 1 << 8}, {"ZR", 1 << 9},
    {"PLUS", 1 << 10}, {"MINUS", 1 << 11}, {"LEFT", 1 << 12}, {"UP", 1 << 13}, {"RIGHT", 1 << 14}, {"DOWN", 1 << 15}};
static uint64_t ButtonsOf(std::string text) {
    uint64_t mask = 0;
    for (size_t at = 0; at <= text.size();) {
        const size_t end = std::min(text.find('+', at), text.size());
        for (auto& b : kButtons)
            if (text.substr(at, end - at) == b.first) mask |= b.second;
        at = end + 1;
    }
    return mask;
}
static void Ms(long ms) { usleep(useconds_t(ms) * 1000 * useconds_t(g_slow)); }

// `profile DIR`: the counters of a profiling build (build-basara3.sh
// --profile-build) as the .gcda files -fprofile-use reads. The writer is
// devkitA64's own, linked by run.sh: the format is that compiler's.
struct gcov_info;
extern "C" void __gcov_info_to_gcda(const gcov_info*, void (*)(const char*, void*), void (*)(const void*, unsigned, void*),
                                    void* (*)(unsigned, void*), void*) __attribute__((weak));
static void SaveProfile(const char* dir) {
    const auto list = g_byName.find("basara3_gcov_list"), count = g_byName.find("basara3_gcov_count");
    if (list == g_byName.end() || count == g_byName.end() || __gcov_info_to_gcda == nullptr) {
        Say("profil: ini bukan build profil");
        return;
    }
    struct Out {
        const char* dir;
        FILE* f;
    };
    const unsigned files = *reinterpret_cast<const uint32_t*>(count->second);
    unsigned written = 0;
    for (unsigned i = 0; i < files; ++i) {
        Out out{dir, nullptr};
        __gcov_info_to_gcda(
            reinterpret_cast<gcov_info* const*>(list->second)[i],
            [](const char* name, void* arg) {
                Out* o = static_cast<Out*>(arg);
                const char* base = strrchr(name, '/');
                o->f = fopen((std::string(o->dir) + "/" + (base ? base + 1 : name)).c_str(), "wb");
            },
            [](const void* data, unsigned size, void* arg) {
                if (FILE* f = static_cast<Out*>(arg)->f) fwrite(data, 1, size, f);
            },
            [](unsigned size, void*) { return malloc(size); }, &out);
        if (out.f != nullptr && fclose(out.f) == 0) ++written;
    }
    Say("profil: %u dari %u berkas ditulis ke %s", written, files, dir);
}

// Adegan game (MCHG: cur_maph 0x8050C42C, cur_mapl 0x8050C428; includes/mchg.h di strikers2013-xtreme).
static uint32_t GuestWord(uint32_t at) {
    static const auto it = g_byName.find("WiinxGuestRead32");
    if (it == g_byName.end()) return 0;
    return __builtin_bswap32(uint32_t(reinterpret_cast<uint64_t (*)(uint32_t)>(it->second)(at)));
}
static std::atomic<long> g_scene{-1};
static bool GuestPoke(uint32_t at, uint32_t word) {
    auto wr = g_byName.find("WiinxGuestWrite32");
    if (wr == g_byName.end() || at < 0x80000000u || at >= 0x94000000u) return false;
    reinterpret_cast<void (*)(uint32_t, uint64_t)>(wr->second)(at, __builtin_bswap32(word));
    return true;
}
static uint32_t GuestWordOk(uint32_t at) { return at >= 0x80000000u && at < 0x94000000u && !(at & 3) ? GuestWord(at) : 0; }
// `belok H L H2 L2 ALAMAT KATA`: begitu game meminta adegan H/L, ganti tujuannya dan isi satu kata memori.
struct Belok { long h, l, h2, l2, at, word; };
static std::vector<Belok> g_belok;
static pthread_mutex_t g_belokLock = PTHREAD_MUTEX_INITIALIZER;
// Tugas teratas menu (11_stMenuWork di r13-27096: dua cTASK) supaya terlihat layar mana yang menunggu.
static std::atomic<uint32_t> g_tugas{0};
static void TugasMenu() {
    static uint32_t lalu[2];
    const uint32_t kerja = GuestWordOk(0x8050DA28);
    for (int i = 0; i < 2; ++i) {
        const uint32_t t = kerja ? GuestWordOk(kerja + 4 * i) : 0;
        const uint32_t n = t ? GuestWordOk(t + 12) : 0, max = t ? GuestWordOk(t + 16) : 0;
        const uint32_t f = t && n < max && max < 64 ? GuestWordOk(GuestWordOk(t) + n * 12) : 0;
        if (i == 0) g_tugas = f;
        if (f != lalu[i]) Say("TUGAS%d %08x (gambar %lu)", i, lalu[i] = f, (unsigned long)Tampil());
    }
}
// Tugas save game (8SAVETASK di r13-27956): fungsi yang sedang jalan, hasil callback, jumlah selesai, ukuran, tertulis.
static void TugasSave() {
    static uint32_t lalu[5];
    const uint32_t s = GuestWordOk(0x8050D6CC);
    if (!s) return;
    const uint32_t t = GuestWordOk(s), n = t ? GuestWordOk(t + 12) : 0, max = t ? GuestWordOk(t + 16) : 0;
    const uint32_t kini[5] = {t && n < max && max < 64 ? GuestWordOk(GuestWordOk(t) + n * 12) : 0, GuestWordOk(s + 64),
                              GuestWordOk(s + 68), GuestWordOk(s + 72), GuestWordOk(s + 76)};
    if (!memcmp(kini, lalu, sizeof kini)) return;
    memcpy(lalu, kini, sizeof kini);
    Say("SAVE tugas=%08x hasil=%d selesai=%u ukuran=%u tertulis=%u", kini[0], int(kini[1]), kini[2], kini[3], kini[4]);
}
// Layar pilih save (kerja di r13-27320): tugas, penanda (908), slot (910).
static void TugasSlot() {
    static uint32_t lalu[2];
    const uint32_t k = GuestWordOk(0x8050D948), t = k ? GuestWordOk(k) : 0;
    const uint32_t n = t ? GuestWordOk(t + 12) : 0, max = t ? GuestWordOk(t + 16) : 0;
    const uint32_t kini[2] = {t && n < max && max < 64 ? GuestWordOk(GuestWordOk(t) + n * 12) : 0, k ? GuestWordOk(k + 908) : 0};
    if (!memcmp(kini, lalu, sizeof kini)) return;
    memcpy(lalu, kini, sizeof kini);
    Say("SLOT tugas=%08x penanda=%04x slot=%u", kini[0], kini[1] >> 16, kini[1] >> 8 & 255);
}
static void* SceneThread(void*) {
    // memori game baru ada setelah game mulai membaca disc
    while (g_readBytes < 4000000) Ms(100);
    sleep(2);
    uint32_t h = ~0u, l = ~0u;
    for (;;) {
        const uint32_t a = GuestWord(0x8050C42C), b = GuestWord(0x8050C428);
        if (a != h || b != l) {
            Say("ADEGAN %d/%d (gambar %lu)", int(a), int(b), (unsigned long)Tampil());
            h = a, l = b;
            pthread_mutex_lock(&g_belokLock);
            for (const Belok& x : g_belok)
                if (x.h == long(a) && x.l == long(b)) {
                    if (x.at) GuestPoke(uint32_t(x.at), uint32_t(x.word));
                    const bool ok = GuestPoke(0x8050C42C, uint32_t(x.h2)) && GuestPoke(0x8050C428, uint32_t(x.l2));
                    Say("BELOK %ld/%ld -> %ld/%ld%s", x.h, x.l, x.h2, x.l2, ok ? "" : " GAGAL");
                    break;
                }
            pthread_mutex_unlock(&g_belokLock);
            g_scene = long(a) * 1000 + long(b);
        }
        if (a == 2) TugasMenu();
        TugasSave();
        if (a == 2 && b == 21) TugasSlot();
        usleep(10000);
    }
}

static const char* g_padFile;
static void* PadThread(void*) {
    long at = 0;
    for (;;) {
        FILE* f = fopen(g_padFile, "r");
        if (f == nullptr) {
            Ms(50);
            continue;
        }
        fseek(f, at, SEEK_SET);
        char line[200];
        while (fgets(line, sizeof line, f)) {
            if (strchr(line, '\n') == nullptr) break;  // (half a line: next time)
            at = ftell(f);
            char word[100] = {};
            long a = 0, b = 0, c = 0;
            if (sscanf(line, "press %99s %ld", word, &a) == 2) {
                g_buttons = ButtonsOf(word);
                Ms(a);
                g_buttons = 0;
                Ms(60);
            } else if (sscanf(line, "until %ld %ld %ld %99s", &a, &b, &c, word) == 4) {
                // `until MAPH MAPL DETIK TOMBOL`: tekan berulang sampai adegan itu (MAPL -1: apa saja; TOMBOL -: tanpa tombol)
                const time_t end = time(nullptr) + c;
                const auto there = [&] { const long s = g_scene; return s >= 0 && s / 1000 == a && (b < 0 || s % 1000 == b); };
                while (!there() && time(nullptr) < end) {
                    g_buttons = ButtonsOf(word);
                    Ms(150);
                    g_buttons = 0;
                    Ms(700);
                }
                Say("until %ld/%ld: %s", a, b, there() ? "SAMPAI" : "WAKTU HABIS");
            } else if (sscanf(line, "tugas %lx %ld %99s", &a, &b, word) == 3) {
                // `tugas FUNGSI DETIK TOMBOL`: tekan berulang sampai layar menu dengan tugas itu
                const time_t end = time(nullptr) + b;
                while (g_tugas != uint32_t(a) && time(nullptr) < end) {
                    g_buttons = ButtonsOf(word);
                    Ms(150);
                    g_buttons = 0;
                    Ms(1200);
                }
                Say("tugas %lx: %s", a, g_tugas == uint32_t(a) ? "SAMPAI" : "WAKTU HABIS");
            } else if (Belok x{}; sscanf(line, "belok %ld %ld %ld %ld %lx %lx", &x.h, &x.l, &x.h2, &x.l2, &x.at, &x.word) >= 4) {
                pthread_mutex_lock(&g_belokLock);
                g_belok.push_back(x);
                pthread_mutex_unlock(&g_belokLock);
            } else if (sscanf(line, "wait %ld", &a) == 1) {
                Ms(a);
            } else if (sscanf(line, "lstick %ld %ld %ld", &a, &b, &c) == 3) {
                g_stick[0] = int(a), g_stick[1] = int(b);
                Ms(c);
                g_stick[0] = 0, g_stick[1] = 0;
            } else if (sscanf(line, "rstick %ld %ld %ld", &a, &b, &c) == 3) {
                g_stick[2] = int(a), g_stick[3] = int(b);
                Ms(c);
                g_stick[2] = 0, g_stick[3] = 0;
            } else if (sscanf(line, "monkey %ld %ld", &a, &b) == 2) {
                // Play like a careless person: run about, swing, jump, turn the
                // camera; now and then the menu buttons.
                Say("monyet: %ld detik, benih %ld", a, b);
                unsigned seed = unsigned(b);
                const uint64_t until = GameNs() + uint64_t(a) * 1000000000ull;
                while (GameNs() < until && !g_quit) {
                    const unsigned r = unsigned(rand_r(&seed));
                    if (r % 3 == 0) {
                        g_stick[0] = int((r >> 4) % 65535) - 32767;
                        g_stick[1] = r % 2 ? 32767 : int((r >> 12) % 65535) - 32767;
                    }
                    if (r % 11 == 0) g_stick[2] = int((r >> 6) % 65535) - 32767;
                    if (r % 11 == 1) g_stick[2] = 0;
                    static const uint64_t kUse[] = {1, 1, 1, 8, 8, 8, 8, 4, 4, 2, 1 << 6, 1 << 7, 1 << 8, 1 << 9, 1 << 9};
                    g_buttons = r % 97 == 0 ? 1u << 10 : kUse[(r >> 8) % (sizeof kUse / sizeof *kUse)];
                    Ms(40 + long((r >> 16) % 160));
                    g_buttons = 0;
                    Ms(30 + long((r >> 20) % 90));
                }
                for (auto& s : g_stick) s = 0;
            } else if (sscanf(line, "peek %lx %lx %ld", &a, &b, &c) == 3) {
                // `peek POINTER OFFSET COUNT`: words of the game's memory behind a pointer
                auto it = g_byName.find("WiinxGuestRead32");
                if (it != g_byName.end()) {
                    // (it answers the bytes as they lie, big-endian)
                    const auto raw = reinterpret_cast<uint32_t (*)(uint32_t)>(it->second);
                    const auto read = [raw](uint32_t from) { return __builtin_bswap32(raw(from)); };
                    const uint32_t base = a ? read(uint32_t(a)) : 0x80000000u, at = a ? base + uint32_t(b) : uint32_t(b);
                    if (base < 0x80000000u || base >= 0x94000000u) {
                        Say("[0x%lx] = 0x%08x, bukan pointer", a, base);
                        c = 0;
                    }
                    for (long n = 0; n < c; ++n) {
                        const uint32_t word = read(at + uint32_t(n) * 4);
                        Say("[0x%x] = 0x%08x (%g)", at + uint32_t(n) * 4, word, double(__builtin_bit_cast(float, word)));
                    }
                }
            } else if (sscanf(line, "poke %lx %lx %lx", &a, &b, &c) == 3) {
                // `poke POINTER OFFSET WORD`; pointer 0: the offset is the address
                auto rd = g_byName.find("WiinxGuestRead32"), wr = g_byName.find("WiinxGuestWrite32");
                bool done = false;
                if (rd != g_byName.end() && wr != g_byName.end()) {
                    const auto raw = reinterpret_cast<uint32_t (*)(uint32_t)>(rd->second);
                    const uint32_t at = (a ? __builtin_bswap32(raw(uint32_t(a))) : 0) + uint32_t(b);
                    if (at >= 0x80000000u && at < 0x94000000u) {
                        reinterpret_cast<void (*)(uint32_t, uint64_t)>(wr->second)(at, __builtin_bswap32(uint32_t(c)));
                        Say("[0x%x] <- 0x%lx, terbaca 0x%x", at, c, __builtin_bswap32(raw(at)));
                        done = true;
                    }
                }
                if (!done) Say("poke GAGAL");
            } else if (sscanf(line, "atau %lx %lx", &a, &b) == 2) {   // `atau ALAMAT BIT`: nyalakan bit
                GuestPoke(uint32_t(a), GuestWordOk(uint32_t(a)) | uint32_t(b));
                Say("[0x%lx] |= 0x%lx, terbaca 0x%x", a, b, GuestWordOk(uint32_t(a)));
            } else if (sscanf(line, "banding %99s %lx %ld", word, &a, &b) == 3) {
                // `banding FILE ALAMAT UKURAN`: memori game lawan file di kartu SD (jalur dari akar kartu)
                auto it = g_byName.find("WiinxGuestRead32");
                FILE* in = fopen((g_sd + "/" + word).c_str(), "rb");
                long beda = 0, pertama = -1, baca = 0;
                if (in && it != g_byName.end()) {
                    const auto raw = reinterpret_cast<uint32_t (*)(uint32_t)>(it->second);
                    uint32_t w;
                    for (; baca < b && fread(&w, 4, 1, in) == 1; baca += 4)
                        if (raw(uint32_t(a + baca)) != w && ++beda == 1) pertama = baca;
                }
                if (in) fclose(in);
                Say("BANDING %s: %s, %ld byte dibaca, %ld kata beda, pertama di %ld", word, in ? "ada" : "TIDAK ADA", baca, beda, pertama);
            } else if (sscanf(line, "memory %99s", word) == 1) {
                // the game's MEM1 and MEM2, one after the other, for a look at leisure
                auto it = g_byName.find("WiinxGuestRead32");
                FILE* out = it != g_byName.end() ? fopen(word, "wb") : nullptr;
                if (out) {
                    const auto raw = reinterpret_cast<uint32_t (*)(uint32_t)>(it->second);
                    for (const auto& [from, size] : {std::pair{0x80000000u, 0x1800000u}, std::pair{0x90000000u, 0x4000000u}}) {
                        static uint32_t words[4096];
                        for (uint32_t at = 0; at < size; at += sizeof words) {
                            for (uint32_t n = 0; n < 4096; ++n) words[n] = raw(from + at + n * 4);
                            fwrite(words, 1, sizeof words, out);
                        }
                    }
                    fclose(out);
                }
                Say("memori game -> %s%s", word, out ? "" : " GAGAL");
            } else if (!strncmp(line, "trace", 5)) {
                // logs/gx_trace_<frame>.txt of the next frame
                auto it = g_byName.find("b3_trace_next");
                if (it != g_byName.end()) *reinterpret_cast<volatile uint32_t*>(it->second) = 1;
                Say("rekaman GX%s", it != g_byName.end() ? "" : " GAGAL");
            } else if (sscanf(line, "lukis %ld", &a) == 1) {
                *g_lukis = int(a);
                Say("lukis %ld", a);
            } else if (sscanf(line, "potret %99s %ld", word, &a) >= 1) {
                // `potret NAMA.ppm [FRAME]` (di akar kartu SD): layar digambar selama FRAME (bawaan 3) lalu layar disimpan sebagai PPM
                const int before = *g_lukis;
                const uint64_t from = Tampil(), stop = HostNs() + 600ull * 1000000000ull;
                *g_lukis = 1;
                while (Tampil() < from + uint64_t(a > 0 ? a : 3) && HostNs() < stop) usleep(20000);
                const std::string to = std::string("sdmc:/") + word;
                for (size_t i = to.size() + 1; i-- > 0;) g_potret[i] = to[i];
                while (g_potret[0] != 0 && HostNs() < stop) usleep(20000);
                *g_lukis = before;
                // (tombol berikutnya baru ditekan setelah game kembali cepat)
                for (const uint64_t now = Tampil(); Tampil() < now + 10 && HostNs() < stop;) usleep(20000);
                Say("potret %s: %s (gambar %lu, %.1f detik)", word, access((g_sd + "/" + word).c_str(), F_OK) == 0 ? "ada" : "GAGAL", (unsigned long)Tampil(),
                    double(HostNs() - stop + 600ull * 1000000000ull) / 1e9);
            } else if (sscanf(line, "screen %99s", word) == 1) {
                SaveScreen(word);
            } else if (sscanf(line, "profile %99s", word) == 1) {
                SaveProfile(word);
            } else if (!strncmp(line, "threads", 7)) {
                PrintThreads();
            } else if (!strncmp(line, "quit", 4)) {
                Say("minta keluar");
                g_quit = true;
            } else if (line[0] != '\n' && line[0] != '#') {
                Say("perintah tidak dikenal: %s", line);
            }
        }
        fclose(f);
        Ms(30);
    }
}

// The game thread's processor time: with the same scene, what two builds cost
// can be compared (qemu's time follows the number of instructions, roughly).
static double GameThreadMs() {
    clockid_t clock;
    timespec t{};
    if (g_gameThread == pthread_t{} || pthread_getcpuclockid(g_gameThread, &clock) != 0 || clock_gettime(clock, &t) != 0) return 0;
    return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
}
static void* StatusThread(void*) {
    uint64_t shown = 0, reads = 0, still = 0, words = 0;
    double busy = 0;
    for (;;) {
        sleep(10);
        const uint64_t s = Tampil(), r = g_readBytes, w = g_gpuWords;
        const double ms = GameThreadMs();
        Say("gambar %lu (+%lu, %.1f/dtk) | thread game %.1f ms/gambar | GPU +%.1f MB perintah, %lu draw (%lu indeks) | baca +%.1f MB, %lu berkas | suara %.0f dtk (%.0f%% bunyi) | "
            "RSS %lu MB",
            (unsigned long)s, (unsigned long)(s - shown), double(s - shown) / 10.0, s != shown ? (ms - busy) / double(s - shown) : 0.0, double(w - words) * 4 / 1e6, (unsigned long)(g_draws.exchange(0) + g_indexed.exchange(0)), (unsigned long)g_indices.exchange(0),
            double(r - reads) / 1e6, (unsigned long)g_opened.load(), double(g_audioSamples) / 48000.0,
            g_audioSamples ? 100.0 * double(g_audioLoud) / double(g_audioSamples) : 0.0,
            (unsigned long)(ResidentBytes() >> 20));
        still = s == shown ? still + 1 : 0;
        if (still == 6) {
            Say("MACET? 60 detik tanpa gambar baru; letak semua thread:");
            PrintThreads();
        }
        shown = s, reads = r, words = w, busy = ms;
    }
}

// --------------------------------------------------------------- patches

static uint32_t *g_low, *g_lowEnd, *g_high, *g_highEnd;  // room for stubs on both sides of the program
static bool Reaches(const uint32_t* from, const uint32_t* to) {
    const int64_t d = reinterpret_cast<intptr_t>(to) - reinterpret_cast<intptr_t>(from);
    return d < (127ll << 20) && d > -(127ll << 20);
}
static uint32_t B(const uint32_t* from, const uint32_t* to) { return 0x14000000u | (uint32_t(to - from) & 0x3FFFFFFu); }
static uint32_t* Room(const uint32_t* site, int words) {
    if (Reaches(site, g_high + words)) {
        uint32_t* p = g_high;
        g_high += words;
        if (g_high > g_highEnd) Die("ruang stub atas habis");
        return p;
    }
    if (Reaches(site, g_low)) {
        uint32_t* p = g_low;
        g_low += words;
        if (g_low > g_lowEnd) Die("ruang stub bawah habis");
        return p;
    }
    return nullptr;
}

static void OnAppInit() {
    // What __appInit does for us: the SD card. (Every service it would open
    // has a replacement here or answers with an error.)
    const Result rc = reinterpret_cast<Result (*)()>(g_byName.at("fsdevMountSdmc"))();
    Say("kartu SD: rc=0x%x, akar %s", rc, g_sd.c_str());
}

struct Hook {
    const char* name;
    void* to;
};
#define SVC(n) {"svc" #n, (void*)H_svc##n}
#define FN(n) {#n, (void*)H_##n}
#define OK(n) {#n, (void*)H_Ok}
#define NO(n) {#n, (void*)H_NotHere}
static const Hook kHooks[] = {
    SVC(QueryMemory), SVC(SetHeapSize), SVC(SetMemoryPermission), SVC(SetMemoryAttribute), SVC(MapMemory),
    SVC(UnmapMemory), SVC(GetInfo), SVC(CreateThread), SVC(StartThread), SVC(ExitThread), SVC(CloseHandle),
    SVC(ResetSignal), SVC(SleepThread), SVC(SetThreadPriority), SVC(SetThreadCoreMask),
    SVC(GetCurrentProcessorNumber), SVC(WaitSynchronization), SVC(ArbitrateLock), SVC(ArbitrateUnlock),
    SVC(WaitProcessWideKeyAtomic), SVC(SignalProcessWideKey), SVC(Break), SVC(ExitProcess), SVC(SendSyncRequest),
    NO(svcSetThreadActivity), NO(svcGetThreadContext3), NO(svcConnectToNamedPort), NO(svcCreateTransferMemory),
    NO(svcMapSharedMemory), NO(svcUnmapSharedMemory), NO(svcUnmapTransferMemory),
    {"__appInit", (void*)OnAppInit}, OK(__appExit),
    {"__syscall_clock_gettime", (void*)H_clock_gettime}, {"__syscall_gettod_r", (void*)H_gettod},
    FN(fsOpenSdCardFileSystem), FN(fsFsCreateFile), FN(fsFsDeleteFile), FN(fsFsCreateDirectory),
    FN(fsFsDeleteDirectory), {"fsFsRenameFile", (void*)H_fsFsRename}, {"fsFsRenameDirectory", (void*)H_fsFsRename},
    FN(fsFsGetEntryType), FN(fsFsOpenFile), FN(fsFsOpenDirectory), {"fsFsGetFreeSpace", (void*)H_fsFsGetSpace},
    {"fsFsGetTotalSpace", (void*)H_fsFsGetSpace}, {"fsFsGetFileTimeStampRaw", (void*)H_fsFsGetTime}, OK(fsFsCommit),
    OK(fsFsClose), FN(fsFileRead), FN(fsFileWrite), FN(fsFileFlush), FN(fsFileSetSize), FN(fsFileGetSize),
    FN(fsFileClose), FN(fsDirRead), FN(fsDirClose),
    OK(nvInitialize), OK(nvExit), OK(nvGpuInit), OK(nvGpuExit), OK(nvMapInit), OK(nvMapExit), OK(nvFenceInit),
    OK(nvFenceExit), OK(nvFenceWait), OK(nvMultiFenceWait), FN(nvGpuGetCharacteristics), FN(nvGpuGetZcullCtxSize),
    FN(nvGpuGetZcullInfo), FN(nvMapCreate), FN(nvMapClose), FN(nvAddressSpaceCreate), OK(nvAddressSpaceClose),
    FN(nvAddressSpaceAlloc), OK(nvAddressSpaceFree), FN(nvAddressSpaceMap), FN(nvAddressSpaceMapFixed),
    OK(nvAddressSpaceModify), FN(nvAddressSpaceUnmap), FN(nvGpuChannelCreate), OK(nvGpuChannelClose),
    OK(nvGpuChannelZcullBind), FN(nvGpuChannelAppendEntry), FN(nvGpuChannelKickoff),
    NO(nvGpuChannelGetErrorInfo), NO(nvGpuChannelGetErrorNotification),
    FN(dkvkAmbilFungsi), FN(dkvkEkstensiPermukaan), FN(dkvkBuatPermukaan),
    FN(nwindowGetDefault), FN(nwindowIsValid), FN(nwindowGetDimensions), OK(nwindowSetDimensions), OK(nwindowSetCrop),
    OK(nwindowSetTransform), OK(nwindowSetSwapInterval), FN(nwindowConfigureBuffer), FN(nwindowDequeueBuffer),
    FN(nwindowQueueBuffer), FN(nwindowReleaseBuffers),
    OK(framebufferCreate), OK(framebufferMakeLinear), OK(framebufferClose), FN(framebufferBegin), FN(framebufferEnd),
    OK(audoutInitialize), OK(audoutExit), OK(audoutStartAudioOut), OK(audoutStopAudioOut),
    FN(audoutAppendAudioOutBuffer), FN(audoutWaitPlayFinish), OK(consoleInit), OK(consoleUpdate),
    OK(consoleExit),
    OK(audrenInitialize), OK(audrenExit), OK(audrenStartAudioRenderer), FN(audrvUpdate), FN(audrvVoiceInit),
    FN(audrvVoiceStop), FN(audrvVoiceIsPlaying), FN(audrvVoiceAddWaveBuf),
    FN(padUpdate), OK(padConfigureInput), FN(appletMainLoop), FN(appletGetOperationMode), OK(appletSetCpuBoostMode),
    {"hidGetSixAxisSensorStates", (void*)H_NoStates}, {"hidGetTouchScreenStates", (void*)H_NoStates},
    OK(hidGetSixAxisSensorHandles), OK(hidInitializeTouchScreen), OK(hidInitializeVibrationDevices),
    OK(hidSendVibrationValues), OK(hidSetNpadJoyHoldType), OK(hidStartSixAxisSensor), OK(hidStopSixAxisSensor),
    NO(hidLaShowControllerSupport), NO(accountInitialize), NO(accountGetPreselectedUser), NO(accountGetLastOpenedUser),
    NO(socketInitialize), OK(socketExit), NO(smInitialize), OK(smExit), NO(clkrstInitialize), NO(apmInitialize),
};

static void Load(const char* path) {
    const int fd = open(path, O_RDONLY);
    struct stat s;
    if (fd < 0 || fstat(fd, &s) != 0) Die("ELF tidak terbuka");
    const char* file = static_cast<const char*>(mmap(nullptr, size_t(s.st_size), PROT_READ, MAP_PRIVATE, fd, 0));
    const auto* eh = reinterpret_cast<const Elf64_Ehdr*>(file);
    const auto* ph = reinterpret_cast<const Elf64_Phdr*>(file + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; ++i)
        if (ph[i].p_type == PT_LOAD) g_size = std::max<uintptr_t>(g_size, ph[i].p_vaddr + ph[i].p_memsz);
    g_size = (g_size + 0x1FFFFF) & ~0x1FFFFFull;  // (__argdata__ behind the end too)
    g_base = 0x200000000ull;
    constexpr size_t kStubs = 16 << 20;
    g_low = static_cast<uint32_t*>(MapAt(g_base - kStubs, kStubs, PROT_READ | PROT_WRITE | PROT_EXEC));
    g_lowEnd = g_low + kStubs / 4;
    MapAt(g_base, g_size, PROT_READ | PROT_WRITE);
    g_high = static_cast<uint32_t*>(MapAt(g_base + g_size, kStubs, PROT_READ | PROT_WRITE | PROT_EXEC));
    g_highEnd = g_high + kStubs / 4;
    uintptr_t textEnd = 0;
    for (int i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        memcpy(reinterpret_cast<void*>(g_base + ph[i].p_vaddr), file + ph[i].p_offset, ph[i].p_filesz);
        if (ph[i].p_flags & PF_X) textEnd = g_base + ph[i].p_vaddr + ph[i].p_filesz;
        const uint64_t from = g_base + ph[i].p_vaddr;
        const uint64_t end = i + 1 < eh->e_phnum && ph[i + 1].p_type == PT_LOAD ? g_base + ph[i + 1].p_vaddr : g_base + g_size;
        AddRegion(from, end - from, ph[i].p_flags & PF_W ? MemType_CodeMutable : MemType_CodeStatic,
                  ph[i].p_flags & PF_X ? Perm_Rx : ph[i].p_flags & PF_W ? Perm_Rw : Perm_R);
    }
    const auto* sh = reinterpret_cast<const Elf64_Shdr*>(file + eh->e_shoff);
    for (int i = 0; i < eh->e_shnum; ++i) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        const char* names = file + sh[sh[i].sh_link].sh_offset;
        const auto* sym = reinterpret_cast<const Elf64_Sym*>(file + sh[i].sh_offset);
        for (size_t n = 0; n < sh[i].sh_size / sizeof *sym; ++n) {
            if (sym[n].st_shndx == SHN_UNDEF) continue;
            if (ELF64_ST_TYPE(sym[n].st_info) == STT_OBJECT &&
                (!strncmp(names + sym[n].st_name, "basara3_gcov_", 13) || !strncmp(names + sym[n].st_name, "b3_trace_", 9) ||
                 !strncmp(names + sym[n].st_name, "dkvk", 4))) {
                g_byName[names + sym[n].st_name] = g_base + sym[n].st_value;  // (`profile`, `trace`)
            }
            if (ELF64_ST_TYPE(sym[n].st_info) != STT_FUNC) continue;
            const char* name = names + sym[n].st_name;
            g_symbols.push_back({g_base + sym[n].st_value, name});
            g_byName.emplace(name, g_base + sym[n].st_value);
        }
    }
    if (g_symbols.empty()) Die("ELF tanpa tabel simbol");
    const auto object = [](const char* name) { const auto it = g_byName.find(name); return it == g_byName.end() ? 0 : it->second; };
    g_tampil = reinterpret_cast<volatile uint32_t*>(object("dkvkTampil"));
    g_lukis = reinterpret_cast<volatile int*>(object("dkvkLukis"));
    g_potret = reinterpret_cast<volatile char*>(object("dkvkPotret"));
    if (!g_tampil || !g_lukis || !g_potret) Die("ELF ini bukan build renderer Vulkan");
    std::sort(g_symbols.begin(), g_symbols.end(), [](const Symbol& a, const Symbol& b) { return a.at < b.at; });

    *g_lukis = getenv("PCRUN_LUKIS") != nullptr;
    // The console functions
    int hooked = 0;
    for (const Hook& h : kHooks) {
        auto it = g_byName.find(h.name);
        if (it == g_byName.end()) continue;
        auto* site = reinterpret_cast<uint32_t*>(it->second);
        uint32_t* stub = Room(site, 4);
        if (stub == nullptr) Die(h.name);
        stub[0] = 0x58000050;  // ldr x16, #8
        stub[1] = 0xD61F0200;  // br x16
        memcpy(stub + 2, &h.to, 8);
        *site = B(site, stub);
        ++hooked;
    }
    if (auto it = g_byName.find("__cxa_throw"); it != g_byName.end()) {
        auto* site = reinterpret_cast<uint32_t*>(it->second);
        const uint32_t op = *site;
        const bool pcrel = (op & 0x1F000000u) == 0x10000000u || (op & 0x7C000000u) == 0x14000000u ||
                           (op & 0x3B000000u) == 0x18000000u || (op & 0x7C000000u) == 0x34000000u;
        uint32_t* stub = pcrel ? nullptr : Room(site, 12);
        if (stub != nullptr) {
            if (reinterpret_cast<uintptr_t>(stub) % 8 != 0) *stub++ = 0xD503201Fu, Room(site, 1);
            const void* to = reinterpret_cast<const void*>(CatatLempar);
            stub[0] = 0xA9BE07E0u;            // stp x0, x1, [sp, #-32]!
            stub[1] = 0xA9017BE2u;            // stp x2, x30, [sp, #16]
            stub[2] = 0x58000010u | 6u << 5;  // ldr x16, stub + 8
            stub[3] = 0xD63F0200u;            // blr x16
            stub[4] = 0xA9417BE2u;            // ldp x2, x30, [sp, #16]
            stub[5] = 0xA8C207E0u;            // ldp x0, x1, [sp], #32
            stub[6] = op;
            stub[7] = B(stub + 7, site + 1);
            memcpy(stub + 8, &to, 8);
            *site = B(site, stub);
        } else Say("__cxa_throw tidak dilacak");
    }

    // Registers the PC answers differently: the thread's block (tpidrro_el0),
    // the 19.2 MHz counter (cntpct_el0) and its frequency.
    uint64_t hostHz;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(hostHz));
    const uint64_t scale = uint64_t((__uint128_t(19200000) << 64) / hostHz / g_slow);
    if (hostHz <= 19200000) Die("jam qemu terlalu lambat");
    const intptr_t tls = reinterpret_cast<intptr_t>(&t_hosTls) - reinterpret_cast<intptr_t>(__builtin_thread_pointer());
    if (tls < 0 || tls % 8 != 0 || tls / 8 > 4095) Die("letak TLS");
    int tlsReads = 0, clockReads = 0, far = 0;
    for (auto* p = reinterpret_cast<uint32_t*>(g_base); p < reinterpret_cast<uint32_t*>(textEnd); ++p) {
        const uint32_t op = *p & ~31u, rd = *p & 31u;
        if (op == 0xD53BD060u) {  // mrs xN, tpidrro_el0
            uint32_t* stub = Room(p, 3);
            if (stub == nullptr) { ++far; continue; }
            stub[0] = 0xD53BD040u | rd;  // mrs xN, tpidr_el0
            stub[1] = 0xF9400000u | uint32_t(tls / 8) << 10 | rd << 5 | rd;  // ldr xN, [xN, #tls]
            stub[2] = B(stub + 2, p + 1);
            *p = B(p, stub);
            ++tlsReads;
        } else if (op == 0xD53BE020u || op == 0xD53BE040u) {  // cntpct_el0, cntvct_el0
            uint32_t* stub = Room(p, 8);
            if (stub == nullptr) { ++far; continue; }
            const uint32_t t = rd == 16 ? 17 : 16;
            if (reinterpret_cast<uintptr_t>(stub) % 8 != 0) {
                *stub++ = 0xD503201F;
                Room(p, 1);
            }
            stub[0] = 0xF81F0FE0u | t;                          // str xT, [sp, #-16]!
            stub[1] = 0xD53BE040u | rd;                         // mrs xN, cntvct_el0
            stub[2] = 0x58000080u | t;                          // ldr xT, #16 (stub + 6)
            stub[3] = 0x9BC07C00u | t << 16 | rd << 5 | rd;     // umulh xN, xN, xT
            stub[4] = 0xF84107E0u | t;                          // ldr xT, [sp], #16
            stub[5] = B(stub + 5, p + 1);
            memcpy(stub + 6, &scale, 8);
            *p = B(p, stub);
            ++clockReads;
        } else if (op == 0xD53BE000u) {  // cntfrq_el0
            uint32_t* stub = Room(p, 3);
            if (stub == nullptr) { ++far; continue; }
            stub[0] = 0xD2800000u | (19200000u & 0xFFFFu) << 5 | rd;       // movz
            stub[1] = 0xF2A00000u | (19200000u >> 16) << 5 | rd;           // movk, lsl 16
            stub[2] = B(stub + 2, p + 1);
            *p = B(p, stub);
        }
    }
    __builtin___clear_cache(reinterpret_cast<char*>(g_base), reinterpret_cast<char*>(textEnd));
    for (int i = 0; i < eh->e_phnum; ++i)
        if (ph[i].p_type == PT_LOAD && !(ph[i].p_flags & PF_W))
            mprotect(reinterpret_cast<void*>(g_base + ph[i].p_vaddr), (ph[i].p_filesz + 4095) & ~4095ull,
                     ph[i].p_flags & PF_X ? PROT_READ | PROT_EXEC : PROT_READ);
    Say("dimuat: %lu MB, %zu fungsi, %d diganti, %d baca TLS, %d baca jam, %d tak terjangkau",
        (unsigned long)(g_size >> 20), g_symbols.size(), hooked, tlsReads, clockReads, far);
    if (far != 0) Die("ada register konsol yang tidak tertambal");
}

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "pakai: pcrun ELF AKAR_SD BERKAS_TOMBOL\n");
        return 2;
    }
    g_sd = argv[2];
    g_padFile = argv[3];
    struct sigaction act{};
    act.sa_flags = SA_SIGINFO | SA_ONSTACK;
    act.sa_sigaction = OnFault;
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT}) sigaction(s, &act, nullptr);
    act.sa_flags |= SA_RESTART;
    act.sa_sigaction = OnWhere;
    sigaction(SIGUSR1, &act, nullptr);

    Load(argv[1]);
    MapAt(kHeapAt, kHeapSize, PROT_READ | PROT_WRITE);
    AddRegion(kHeapAt, kHeapSize, MemType_Heap, Perm_Rw);
    constexpr uint64_t kMainStack = 1 << 20;
    const uint64_t mainStackAt = kStackAt - (2 << 20);
    MapAt(mainStackAt, kMainStack, PROT_READ | PROT_WRITE);
    AddRegion(mainStackAt, kMainStack, MemType_MappedMemory, Perm_Rw);

    HosThread* first = NewThread();
    static char arguments[] = "sdmc:/switch/Inazuma-Switch/Inazuma-Switch.nro";
    static ConfigEntry config[8] = {};
    config[0] = {EntryType_MainThreadHandle, 0, {first->handle, 0}};
    config[1] = {EntryType_OverrideHeap, 0, {kHeapAt, kHeapSize}};
    config[2] = {EntryType_Argv, 0, {0, uint64_t(arguments)}};
    config[3] = {EntryType_AppletType, 0, {AppletType_Application, 0}};
    config[4] = {EntryType_HosVersion, 0, {MAKEHOSVERSION(18, 1, 0), 0}};
    config[5] = {EntryType_EndOfList, 0, {0, 0}};

    pthread_t helper;
    pthread_create(&helper, nullptr, PadThread, nullptr);
    pthread_create(&helper, nullptr, StatusThread, nullptr);
    pthread_create(&helper, nullptr, SceneThread, nullptr);

    // (x1 = -1 is how a homebrew loader says "this is a .nro", see _start)
    struct Boot {
        static void* Run(void* p) {
            HosThread* t = static_cast<HosThread*>(p);
            t_self = t;
            t_hosTls = t->tls;
            SignalStack();
            EnterOn(reinterpret_cast<void*>(kStackAt - (2 << 20) + kMainStack), reinterpret_cast<void*>(g_base),
                    uint64_t(config), ~0ull);
        }
    };
    first->started = true;
    if (pthread_create(&first->host, nullptr, Boot::Run, first) != 0) Die("pthread_create");
    g_gameThread = first->host;
    for (;;) pause();
}
