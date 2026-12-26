// Membuat shader (SPIR-V) untuk satu susunan register GX: hanya berisi tahap TEV, lampu, dan koordinat yang dipakai.
#pragma once
#include "gx_frame.h"

// blok register, tata letak std140
struct BlokXf {
    float pos[64][4], nrm[32][4], post[64][4];
    struct { float warna[4], cosatt[4], distatt[4], pos[4], dir[4]; } lampu[8];   // warna 0-1
    float amb[2][4], mat[2][4];
    float proj[4], projz[4], vp[4], vpz[4];     // projz = (p4, p5, orto, 0); vp = (sx, sy, ox, oy); vpz = (sz, oz, lebar, tinggi EFB)
    uint32_t mtx[4];                            // indeks matriks: posisi, tekstur 0-7 dipadatkan (6 bit) di register A dan B
};
struct BlokTev {
    float reg0[4][4];                           // PREV, C0-C2 dibagi 255 (bisa di luar 0-1)
    float reg8[4][4];                           // sama, dipotong 8 bit
    float konst[4][4];
    float skala[16][4];                         // per tahap: koordinat -> uv (xy), koordinat -> texel (zw)
    float skalat[4][4];                         // per tahap tak langsung: koordinat -> uv
    float indm[6][4];                           // per matriks: baris 0 dan 1 (sudah dikali skala), w = skala
    float lain[4];                              // ref alfa 0, ref alfa 1, alfa tujuan (0-1), 0
    float kabutw[4], kabutp[4];                 // warna 0-1; a, b, c, skala kedalaman
};
std::vector<uint32_t> shader_vertex(const GxPipe &p);
std::vector<uint32_t> shader_fragment(const GxPipe &p);
