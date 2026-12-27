// Hanya simulasi: jurus dilewati karena paket datanya tidak ada di data uji. Disertakan dari guest.cpp.
volatile bool g_tanpaJurus;
ASLI(8009C4F0)
extern "C" void __wrap_func_8009C4F0(CpuContext *c) { if (!g_tanpaJurus) __real_func_8009C4F0(c); }   // waza_start_check
// berkas pengganti kadang bukan tekstur: anggap kosong (game asli berhenti dengan "tex type err")
ASLI(80336A90)
extern "C" void __wrap_func_80336A90(CpuContext *c) {   // shdTexOpen(data, nomor)
    if (c->gpr[3] && MemoryInline::Read32Slow(c->gpr[3]) != 0x53485458) { host_log("[uji] tekstur %d kosong", int(c->gpr[4])); c->gpr[3] = 0; }
    __real_func_80336A90(c);
}
