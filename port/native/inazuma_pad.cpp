// Kontroler bawaan: Classic Controller di Wii Remote, seperti Rune-Frontier.
// Game memilih tombol menurut byte per kanal di r13-28864 (-1 tidak ada, 0 Wii Remote, 1 Nunchuk, 2 Classic);
// aslinya diisi wp_ExtensionCB__Fll. Di sini dijaga tetap 2 selama gamepad Switch tersambung.
#include "hle_stubs.h"
#include "memory.h"
#include "wii_remote_input.h"

#include <cstdint>

namespace {
constexpr uint32_t kJenisKontroler = 0x8050D340u;
constexpr uint8_t kClassic = 2;

void PakaiClassic(CpuContext*) {
    for (uint32_t kanal = 0; kanal < 4; ++kanal) {
        if (WiiRemoteInput::IsRemoteChannel(kanal) && Memory::Read8(kJenisKontroler + kanal) != kClassic) {
            Memory::Write8(kJenisKontroler + kanal, kClassic);
        }
    }
}
const bool g_pasang = [] {
    VI_HLE_AddRetraceHook(PakaiClassic);
    return true;
}();
}  // namespace
