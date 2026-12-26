// Aset game (sys/ dan files/) dibaca dari sdmc:/switch/Inazuma-Switch/game, bukan disc.
// [paths] dvd_root di config.toml tetap didahulukan bila diisi.
#include "runtime_config.h"

extern "C" const char* WiinxDiscDirName() {
    return RuntimeConfigFile::DvdRoot().empty() ? "game" : nullptr;
}
