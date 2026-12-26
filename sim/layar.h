#pragma once
#include "gx_frame.h"
bool layar_init(int skala);
bool layar_gambar(const GxFrame *frame, const char *simpan);   // simpan = berkas PPM atau null
