// Fungsi thread yang kembali berakhir di OSExitThread, seperti di Wii (dari basara-3-nx, patch 0009).
#include "ppc_runtime.h"
#include <cstdint>

extern "C" void OSExitThread_HLE_801aa0f0(CpuContext* ctx);
extern "C" void WiinxThreadReturned(CpuContext* cpu, uint32_t) { OSExitThread_HLE_801aa0f0(cpu); }
