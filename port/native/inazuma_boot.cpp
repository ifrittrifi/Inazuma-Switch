// Keadaan memori sebelum kode game berjalan, folder NAND, dan teks konsol game ke log.
#include "memory.h"
#include "nand_path.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

// Awal arena MEM1 sesudah kode mod (0x809D7DC0..), dicetak dan diperiksa tools/siapkan.py.
constexpr uint32_t kArenaLo = 0x809E1DA0u;

// IOS menyediakan /tmp kosong dan ES folder data judul; NAND di kartu SD belum punya keduanya.
static void PrepareNand() {
    const fs::path root = RuntimeNandPath::DiscoverNandRootPath();
    if (root.empty()) return;
    std::error_code ec;
    const fs::path tmp = root / "tmp";
    std::vector<fs::path> old;
    for (fs::directory_iterator it(tmp, ec), end; !ec && it != end; it.increment(ec)) old.push_back(it->path());
    for (const fs::path& p : old) { std::error_code e; fs::remove_all(p, e); }
    for (const fs::path& p : {tmp, root / "title" / "00010004" / "5335534a" / "data"}) {   // "S5SJ"
        std::error_code e;
        fs::create_directories(p, e);
        if (!fs::is_directory(p, e)) std::cerr << "[inazuma] nand: gagal membuat " << p.string() << std::endl;
    }
}

// Sesudah bagian data main.dol dimuat, sebelum kode game.
extern "C" void WiinxAfterDataSections() {
    // OSInit membandingkan IOS yang berjalan (0x80003140) dengan yang diminta disc (0x80003188).
    if (Memory::Read32(0x80003188u) == 0) Memory::Write32(0x80003188u, Memory::Read32(0x80003140u));
    // OSInit 0x802877A0: memakai 0x8000310C bila tidak nol, lalu ClearArena mengosongkan arena.
    Memory::Write32(0x80000030u, kArenaLo);
    Memory::Write32(0x8000310Cu, kArenaLo);
    std::cerr << "[inazuma] kode mod " << std::hex << Memory::Read32(0x809D7DC0u) << ", arena MEM1 0x"
              << Memory::Read32(0x8000310Cu) << "-0x" << Memory::Read32(0x80003110u) << std::dec << std::endl;
    PrepareNand();
}

// OSReport/printf game, satu baris log per baris; dibatasi supaya kartu SD tidak penuh.
extern "C" void WiinxGuestConsoleWrite(const uint8_t* data, uint32_t length) {
    static std::string line;
    static uint32_t written = 0;
    constexpr uint32_t kLimit = 256u * 1024u;
    if (written >= kLimit) return;
    for (uint32_t i = 0; i < length; ++i) {
        const char c = static_cast<char>(data[i]);
        if (c != '\n' && line.size() < 512) {
            if (c != '\r' && c != '\0') line.push_back(c);
            continue;
        }
        std::cerr << "[game] " << line << std::endl;
        written += static_cast<uint32_t>(line.size()) + 8u;
        line.clear();
        if (c != '\n') line.push_back(c);
    }
}
