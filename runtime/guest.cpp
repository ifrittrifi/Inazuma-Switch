// Konteks CPU, tabel fungsi untuk panggilan tidak langsung, dan hook pelacak fungsi SDK.
#include "alamat.h"
#include "config.h"
#include "guest_abi/memory_access.h"
#include "guest_abi/dispatch.h"
#include "host.h"
#include "fiber.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <pthread.h>
#include <string>
#include <string_view>
#include <vector>

struct RegEntry { uint32_t address; void (*fn)(CpuContext *); };
extern const RegEntry g_regTable[];       // dibuat saat build (reg_table.cpp), urut alamat
extern const uint32_t g_regCount;
extern "C" void guest_mmio_status(void);

extern "C" const uint8_t kMkwGuestRegion = 1;
uint32_t FilterScnRendererPathMaskOption(uint32_t v) noexcept { return v; }

namespace {
CpuContext g_cpu{};
std::vector<TranslatedFunctionInfo> g_info;
const char *g_last = "-";
uint32_t g_lastIndirect;
uint64_t g_hooks, g_retrace;
std::vector<uint16_t> g_nomor;   // (alamat - awal) / 4 -> nomor fungsi + 1; 0 = tidak ada
}

CpuContext &GetPersistentCpuContext() { return g_cpu; }

const TranslatedFunctionInfo *TranslatedFunctionRegistry::FindByAddressPtrSlow(uint32_t address) {
    g_lastIndirect = address;
    if (!g_nomor.empty()) {   // sekali baca, bukan pencarian biner di 17 ribu fungsi
        const uint32_t jarak = address - g_info.front().address;
        const uint32_t n = !(jarak & 3) && jarak / 4 < g_nomor.size() ? g_nomor[jarak / 4] : 0;
        return n ? &g_info[n - 1] : nullptr;
    }
    auto it = std::lower_bound(g_info.begin(), g_info.end(), address,
                               [](const TranslatedFunctionInfo &i, uint32_t a) { return i.address < a; });
    return it != g_info.end() && it->address == address ? &*it : nullptr;
}

// Tabel langsung: alamat guest -> fungsi, sekali baca. Header WiiCompiled memakainya untuk semua
// panggilan tidak langsung; tanpa ini tiap panggilan mencari biner di 17 ribu fungsi.
void TranslatedFunctionRegistry::Finalize() {
    if (g_info.empty()) return;
    static std::vector<uint32_t> slots;
    const uint32_t base = g_info.front().address;
    const uint32_t span = (g_info.back().address - base) / 4 + 1;
    if (g_info.size() < 0xFFFF) {
        g_nomor.assign(span, 0);
        for (size_t i = 0; i < g_info.size(); i++)
            if (!((g_info[i].address - base) & 3)) g_nomor[(g_info[i].address - base) / 4] = uint16_t(i + 1);
    }
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (const auto &i : g_info) {
        const uintptr_t f = reinterpret_cast<uintptr_t>(i.rawCpuInvoker);
        lo = std::min(lo, f); hi = std::max(hi, f);
    }
    const uintptr_t anchor = lo - 4;                  // offset 0 berarti kosong
    if (hi - anchor > UINT32_MAX) return;             // tetap lewat pencarian biner
    slots.assign(span, 0);
    for (const auto &i : g_info)
        if (!((i.address - base) & 3))
            slots[(i.address - base) / 4] = uint32_t(reinterpret_cast<uintptr_t>(i.rawCpuInvoker) - anchor);
    directBase_.store(base, std::memory_order_relaxed);
    directSlots_.store(slots.data(), std::memory_order_relaxed);
    directAnchor_.store(anchor, std::memory_order_relaxed);
    directSpan_.store(span, std::memory_order_release);   // terakhir: baru terlihat
    // tanpa penanda ini panggilan statis (InvokeDirectCpu) tetap mencari biner setiap kali
    lookupPublished_.store(true, std::memory_order_release);
}

[[noreturn]] static void missing(const char *what, uint32_t target, CpuContext *cpu) {
    host_log("[fatal] %s ke 0x%08X (lr=0x%08X ctr=0x%08X r1=0x%08X r3=0x%08X)", what, target,
             cpu ? cpu->lr : 0, cpu ? cpu->ctr : 0, cpu ? cpu->gpr[1] : 0, cpu ? cpu->gpr[3] : 0);
    guest_status();
    host_guest_halt();
}
void RuntimeCrash::FatalMissingGuestTarget(uint32_t t, CpuContext *cpu) noexcept { missing("fungsi tidak ada: panggilan", t, cpu); }
void ReportMissingIndirectJumpTarget(uint32_t t, CpuContext *cpu) { missing("target lompatan tidak ada: lompatan", t, cpu); }

void ShowRuntimeFatalPopup(std::string_view what, std::string_view details) noexcept {
    host_log("[fatal] %.*s: %.*s", (int)what.size(), what.data(), (int)details.size(), details.data());
    guest_status();
    host_guest_halt();
}

extern "C" void GX_HLE_FIFO_Write8(uint8_t v) { gx_write(&v, 1); }
extern "C" void GX_HLE_FIFO_Write16(uint16_t v) { v = __builtin_bswap16(v); gx_write(reinterpret_cast<uint8_t *>(&v), 2); }
extern "C" void GX_HLE_FIFO_Write32(uint32_t v) { v = __builtin_bswap32(v); gx_write(reinterpret_cast<uint8_t *>(&v), 4); }
extern "C" void GX_HLE_FIFO_WriteFloat(float f) { uint32_t v; __builtin_memcpy(&v, &f, 4); GX_HLE_FIFO_Write32(v); }
extern "C" void GX_HLE_FIFO_WriteCommand(uint8_t c, uint32_t a, uint32_t b) { GX_HLE_FIFO_Write8(c); GX_HLE_FIFO_Write32(a); GX_HLE_FIFO_Write32(b); }
extern "C" void GX_HLE_FIFO_WriteBurst(const uint8_t *d, uint32_t n) { gx_write(d, n); }

static void thread_chain(const char *who, uint32_t context, uint32_t sp);   // threads.inc
static void ax_report();                                                     // ax.inc
static void thread_status();                                                 // tunggu.inc

extern "C" void guest_status(void) {
    // retrace hanya maju bila game menganggur: kalau diam, catat di mana kode game berputar
    static uint64_t lastRetrace;
    if (g_retrace && g_retrace == lastRetrace) {
        host_log("[macet] retrace tidak maju; lr=0x%08X ctr=0x%08X", g_cpu.lr, g_cpu.ctr);
        thread_chain("macet", 0, g_cpu.gpr[1]);
    }
    lastRetrace = g_retrace;
    GxStats s; gx_get_stats(&s);
    host_log("[status] fungsi SDK terakhir=%s pencarian_lambat_terakhir=0x%08X hook=%llu retrace=%llu", g_last, g_lastIndirect,
             (unsigned long long)g_hooks, (unsigned long long)g_retrace);
    host_log("[status] gx byte=%llu draw=%llu vertex=%llu dl=%llu frame=%llu error=%llu", (unsigned long long)s.bytes,
             (unsigned long long)s.draws, (unsigned long long)s.vertices, (unsigned long long)s.display_lists,
             (unsigned long long)s.frames, (unsigned long long)s.errors);
    static uint64_t start = host_us();
    host_log("[waktu] detik=%llu cpu_siapkan_ms=%llu cpu_rekam_gpu_ms=%llu disc_ms=%llu tunggu_ms=%llu tunggu_gx_ms=%llu gpu_ms=%llu urai_menunggu_gpu_ms=%llu",
             (unsigned long long)((host_us() - start) / 1000000), (unsigned long long)(g_perf[PERF_DRAW] / 1000),
             (unsigned long long)(g_perf[PERF_SHOW] / 1000), (unsigned long long)(g_perf[PERF_DISC] / 1000),
             (unsigned long long)(g_perf[PERF_WAIT] / 1000), (unsigned long long)(g_perf[PERF_GXWAIT] / 1000),
             (unsigned long long)(g_perf[PERF_GPU] / 1000), (unsigned long long)(gx_tunggu_layar() / 1000));
    thread_status();
    ax_report();
    guest_mmio_status();
}

static void trace(const char *name, CpuContext *c) {
    static const char *seen[64]; static uint32_t count[64];
    g_last = name; g_hooks++;
    for (int i = 0; i < 64; i++) {
        if (!seen[i]) seen[i] = name;
        if (seen[i] == name) {
            if (count[i]++ < 5) host_log("[sdk] %s(r3=0x%08X r4=0x%08X r5=0x%08X) lr=0x%08X", name, c->gpr[3], c->gpr[4], c->gpr[5], c->lr);
            return;
        }
    }
}

// Hook lewat linker: -Wl,--wrap=func_XXXXXXXX (daftar di hooks.txt).
#define TRACE(addr, name) extern "C" void __real_func_##addr(CpuContext *); \
    extern "C" void __wrap_func_##addr(CpuContext *c) { trace(name, c); __real_func_##addr(c); }
#define SKIP(addr, name, body) extern "C" void __wrap_func_##addr(CpuContext *c) { trace(name, c); body; }
#ifndef __SWITCH__
void sim_tumpukan(const char *);
#endif
#include "ios.inc"
#ifdef __SWITCH__
extern "C" uint32_t threadGetCurHandle(void);
extern "C" uint32_t svcSetThreadCoreMask(uint32_t handle, int32_t core, uint32_t mask);
#endif
#include "dvd.inc"
#include "threads.inc"
#include "tunggu.inc"
#include "ax.inc"
#include "alarm.inc"
#include "pad.inc"
#include "cheat.inc"
#include "vi.inc"
#include "hooks.inc"
#ifndef __SWITCH__
#include "../sim/uji.inc"
#endif

extern "C" void guest_run(void) {
    g_info.resize(g_regCount);
    for (uint32_t i = 0; i < g_regCount; i++) {
        g_info[i].address = g_regTable[i].address;
        g_info[i].entryPoint = reinterpret_cast<void *>(g_regTable[i].fn);
        g_info[i].rawCpuInvoker = g_regTable[i].fn;
    }
    TranslatedFunctionRegistry::Finalize();
    host_log("tabel panggilan langsung: %u slot", TranslatedFunctionRegistry::FindDirectIndirectOffset(kMulai) ? g_regCount : 0);
    const TranslatedFunctionInfo *start = TranslatedFunctionRegistry::FindByAddressPtr(kMulai);
    if (!start) { host_log("fungsi awal tidak ada"); return; }
    g_cpu.msr = 0x2000;                 // FPU aktif
    g_cpu.hid2 = 0xE0000000;            // paired single aktif
    g_cpu.gpr[1] = 0x809D7DA0;
    CpuContextScope scope(&g_cpu);
    host_log("masuk ke kode game (%u fungsi terdaftar)", g_regCount);
    start->rawCpuInvoker(&g_cpu);
    host_log("fungsi awal kembali (r3=0x%08X)", g_cpu.gpr[3]);
    guest_status();
}
