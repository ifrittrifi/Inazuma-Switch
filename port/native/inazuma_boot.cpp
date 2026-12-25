// Keadaan memori sebelum kode game berjalan, folder NAND, dan teks konsol game ke log.
#include "memory.h"
#include "nand_path.h"

#include <cstdint>
#include <ctime>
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

// Di Wii time base sudah berisi waktu setempat sejak 1-1-2000 saat game dijalankan (OSGetTime ->
// OSTicksToCalendarTime); game memakainya untuk tanggal save dan jadwal latihan di clubroom.
extern "C" void PPC_SetTimeBaseOrigin(uint64_t ticks);
static uint64_t WiiTicks(const std::tm& t) {
    int y = t.tm_year + 1900, m = t.tm_mon + 1;
    if (m <= 2) --y, m += 12;
    const int64_t hari = 365LL * y + y / 4 - y / 100 + y / 400 + (153 * (m - 3) + 2) / 5 + t.tm_mday - 1 - 730425;   // 730425: 1-1-2000
    const int64_t detik = hari * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    return detik > 0 ? static_cast<uint64_t>(detik) * 60750000u : 0;
}
static void AturJam() {
    const std::time_t kini = std::time(nullptr);
    std::tm t{};
    if (kini <= 0 || localtime_r(&kini, &t) == nullptr) return;
    PPC_SetTimeBaseOrigin(WiiTicks(t));
    std::cerr << "[inazuma] jam " << t.tm_year + 1900 << '-' << t.tm_mon + 1 << '-' << t.tm_mday << ' ' << t.tm_hour
              << ':' << t.tm_min << std::endl;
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
    AturJam();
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
