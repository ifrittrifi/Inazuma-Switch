// Uji perender tanpa game: perintah GX buatan sendiri dikirim ke gx.cpp, digambar gpu.cpp, disimpan sebagai PPM.
// Pakai: gputest <folder keluaran>
#include "host.h"
#include "layar.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>

alignas(4096) static uint8_t ram[0x01800000];
extern "C" const uint8_t *guest_ptr(uint32_t a, uint32_t n) { a &= 0x1FFFFFFF; return a + uint64_t(n) <= sizeof ram ? ram + a : nullptr; }
extern "C" void host_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
extern "C" void host_guest_halt(void) { exit(1); }

static void u8(uint8_t v) { gx_write(&v, 1); }
static void u16(uint16_t v) { v = __builtin_bswap16(v); gx_write((uint8_t *)&v, 2); }
static void u32(uint32_t v) { v = __builtin_bswap32(v); gx_write((uint8_t *)&v, 4); }
static void f32(float f) { uint32_t v; memcpy(&v, &f, 4); u32(v); }
static void bp(uint32_t r, uint32_t v) { u8(0x61); u32(r << 24 | (v & 0xFFFFFF)); }
static void cp(uint8_t r, uint32_t v) { u8(8); u8(r); u32(v); }
static void xf(uint16_t at, std::initializer_list<uint32_t> v) { u8(0x10); u16(uint16_t(v.size() - 1)); u16(at); for (uint32_t x : v) u32(x); }
static uint32_t b(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }

static void awal(bool orto) {
    if (orto) xf(0x1020, {b(2 / 640.f), b(-1), b(-2 / 456.f), b(1), b(-1), b(0), 1});
    else { const float n = 1, f = 100, t = tanf(0.5f); xf(0x1020, {b(1 / (t * 640 / 456)), b(0), b(1 / t), b(0), b(-n / (f - n)), b(-f * n / (f - n)), 0}); }
    xf(0x101A, {b(320), b(-228), b(16777215), b(320 + 342), b(228 + 342), b(16777215)});
    xf(0x0000, {b(1), 0, 0, 0, 0, b(1), 0, 0, 0, 0, b(1), 0});
    xf(0x0400, {b(1), 0, 0, 0, b(1), 0, 0, 0, b(1)});
    xf(0x00F0, {b(1), 0, 0, 0, 0, b(1), 0, 0, 0, 0, b(1), 0});
    xf(0x1018, {0u | 60u << 6 | 60u << 12, 0});
    bp(0x59, 342 / 2 | (342 / 2) << 10);
    bp(0x20, 342 << 12 | 342); bp(0x21, (342 + 639) << 12 | (342 + 455));
    bp(0x43, 0); bp(0x41, 0x18); bp(0x40, 0x17); bp(0xF3, 0x3F0000);
    bp(0xF6, 4); bp(0xF7, 14); bp(0xF8, 0); bp(0xF9, 12); bp(0xFA, 5); bp(0xFB, 13); bp(0xFC, 10); bp(0xFD, 14);
}
static void vcd(bool nrm, bool col, int uv) {   // semua langsung, bilangan pecahan
    cp(0x50, 1 << 9 | (nrm ? 1 << 11 : 0) | (col ? 1 << 13 : 0));
    cp(0x60, uv ? 1 : 0);
    cp(0x70, 1 | 4 << 1 | 4 << 10 | 1 << 13 | 5 << 14 | 1 << 21 | 4 << 22 | 1u << 30);
}
static void tahap(int s, uint32_t ce, uint32_t ae, int map, int coord, int ras) {
    static uint32_t ord[8];
    bp(0xC0 + 2 * s, ce); bp(0xC1 + 2 * s, ae);
    const uint32_t o = (map >= 0 ? map | 64 : 0) | coord << 3 | ras << 7;
    ord[s / 2] = s & 1 ? (ord[s / 2] & 0xFFF) | o << 12 : (ord[s / 2] & 0xFFF000) | o;
    bp(0x28 + s / 2, ord[s / 2]);
}
static uint32_t c4(int a, int b_, int c, int d, int bias = 0, int op = 0, int sk = 0, int out = 0) { return a << 12 | b_ << 8 | c << 4 | d | bias << 16 | op << 18 | 1 << 19 | sk << 20 | out << 22; }
static uint32_t a3(int a, int b_, int c, int d) { return a << 13 | b_ << 10 | c << 7 | d << 4 | 1 << 19; }
static void tekstur(int m, uint32_t addr, int w, int h, int fmt) {
    bp(0x80 + m, 1 | 1 << 2 | 1 << 4 | 4 << 5); bp(0x84 + m, 0);
    bp(0x88 + m, (w - 1) | (h - 1) << 10 | fmt << 20); bp(0x94 + m, addr >> 5);
    bp(0x30 + 2 * m, w - 1); bp(0x31 + 2 * m, h - 1);
}
static void kotak(float x, float y, float w, float h, float z, uint32_t col, bool uv, float us = 1) {
    u8(0x80); u16(4);
    const float p[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (auto &q : p) { f32(x + q[0] * w); f32(y + q[1] * h); f32(z); u32(col); if (uv) { f32(q[0] * us); f32(q[1] * us); } }
}
static void hapus_dan_tampil(bool simpan_alfa = false) {
    bp(0x43, simpan_alfa);
    bp(0x4F, 0xFF40); bp(0x50, 0x6020); bp(0x51, 0xFFFFFF);
    bp(0x49, 0); bp(0x4A, 639 | 455 << 10); bp(0x52, 1 << 14 | 1 << 11);
}
static void ambil(const std::string &f) {
    gx_draw_done();
    GxFrame fr;
    while (!gx_take_frame(fr)) usleep(500);
    printf("%s: %s, %zu perintah, %zu pipeline\n", f.c_str(), layar_gambar(&fr, f.c_str()) ? "ok" : "GAGAL", fr.perintah.size(), fr.pipa.size());
}

int main(int argc, char **argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    gx_reset();
    if (!layar_init(2)) return 1;
    // tekstur: I8 papan catur 32x32, RGB5A3 8x8 gradasi, CMPR 8x8
    const uint32_t T0 = 0x100000, T1 = 0x110000, T2 = 0x120000, TS = 0x200000;
    for (int i = 0; i < 1024; i++) { const int bx = (i / 32) % 4, by = i / 128, x = bx * 8 + i % 8, y = by * 4 + (i / 8) % 4; ram[T0 + i] = ((x / 8) ^ (y / 8)) & 1 ? 255 : 90; }
    for (int i = 0; i < 64; i++) { const uint16_t v = 0x8000 | (i / 2) << 10 | (31 - i / 2) << 5 | 8; ram[T1 + 2 * i] = v >> 8; ram[T1 + 2 * i + 1] = uint8_t(v); }
    for (int k = 0; k < 4; k++) { const uint8_t d[8] = {0xF8, 0, 0, uint8_t(k * 8 + 7), 0x1B, 0x1B, 0xE4, 0xE4}; memcpy(ram + T2 + k * 8, d, 8); }
    hapus_dan_tampil(); ambil(dir + "/0_hapus.ppm");

    // 1: warna vertex, tekstur I8/RGB5A3/CMPR, campuran alfa, tekstur tertukar tahap
    awal(true); vcd(false, true, 1);
    bp(0, 1 | 1 << 4); xf(0x1009, {1}); xf(0x103F, {1}); xf(0x100E, {1, 1, 1, 1}); xf(0x1040, {5 << 7}); xf(0x1012, {0});
    bp(0x40, 0);
    tahap(0, c4(15, 15, 15, 10), a3(7, 7, 7, 5), -1, 0, 0); kotak(20, 20, 180, 180, 0, 0xFF4040FF, true);
    tekstur(0, T0, 32, 32, 1); tahap(0, c4(15, 8, 10, 15), a3(7, 7, 7, 5), 0, 0, 0); kotak(220, 20, 180, 180, 0, 0x40FF40FF, true, 2);
    tekstur(0, T1, 8, 8, 5); tahap(0, c4(15, 15, 15, 8), a3(7, 7, 7, 4), 0, 0, 0); kotak(420, 20, 180, 180, 0, 0xFFFFFFFF, true);
    tekstur(0, T2, 8, 8, 14); kotak(20, 240, 180, 180, 0, 0xFFFFFFFF, true);
    bp(0x41, 0x18 | 1 | 5 << 5 | 4 << 8);
    tahap(0, c4(15, 15, 15, 10), a3(7, 7, 7, 5), -1, 0, 0); kotak(120, 120, 380, 200, 0, 0x2060FF80, true);
    // dua tahap: konstanta + setengah
    bp(0x41, 0x18); bp(0, 1 | 1 << 4 | 1 << 10);
    bp(0xE2, 200 | 1 << 23); bp(0xE3, 40 | 120 << 12 | 1 << 23);   // K1 = (200, 120, 40)
    bp(0xF6, 4 | 13 << 4 | 13 << 14);
    tahap(0, c4(15, 15, 15, 14), a3(7, 7, 7, 5), -1, 0, 0); tahap(1, c4(15, 0, 10, 15, 0, 0, 3), a3(7, 7, 7, 0), -1, 0, 0);
    kotak(420, 240, 180, 180, 0, 0xFFFFFFFF, true);
    hapus_dan_tampil(); ambil(dir + "/1_tev.ppm");

    // 2: bola bercahaya, perspektif, kedalaman, buang sisi belakang; lalu salinan EFB dipakai sebagai tekstur
    awal(false); vcd(true, false, 0);
    bp(0, 1 << 4 | 1 << 14); xf(0x103F, {0}); xf(0x100E, {2 | 1 << 2 | 2 << 7 | 0 << 9, 0, 0, 0});
    xf(0x100A, {0x303030FF, 0}); xf(0x100C, {0xFFC040FF, 0});
    xf(0x0603, {0xFFFFFFFF, b(1), 0, 0, b(1), 0, 0, b(5), b(8), b(5), 0, 0, 0});
    tahap(0, c4(15, 15, 15, 10), a3(7, 7, 7, 5), -1, 0, 0);
    for (int k = 0; k < 2; k++) {
        xf(0x0003, {b(k ? 1.2f : -0.6f)}); xf(0x000B, {b(k ? -6.f : -5.f)});
        for (int i = 0; i < 16; i++) {
            u8(0x98); u16(2 * 33);
            for (int j = 0; j <= 32; j++) for (int s = 0; s < 2; s++) {
                const float p = float(M_PI) * (i + s) / 16, q = 2 * float(M_PI) * j / 32;
                const float n[3] = {sinf(p) * cosf(q), cosf(p), sinf(p) * sinf(q)};
                for (float v : n) f32(v * 1.4f);
                for (float v : n) f32(v);
            }
        }
    }
    bp(0x49, 0); bp(0x4A, 639 | 455 << 10); bp(0x4B, TS >> 5); bp(0x52, 1 << 9 | (6 & 7) << 4);   // RGBA8, setengah
    awal(true); vcd(false, true, 1); bp(0, 1 | 1 << 4); xf(0x103F, {1}); xf(0x100E, {1, 1, 1, 1}); bp(0x40, 0);
    xf(0x0003, {0}); xf(0x000B, {0});
    tekstur(0, TS, 320, 228, 6); tahap(0, c4(15, 8, 10, 15), a3(7, 7, 7, 5), 0, 0, 0); kotak(400, 290, 220, 150, 0, 0xFFFFFFFF, true);
    hapus_dan_tampil(); ambil(dir + "/2_cahaya.ppm");

    // 3: kiri = salinan layar; kanan = tekstur berawalan nol yang dimuat di alamat bekas salinan (tulisan babak)
    const uint32_t TB = 0x300000;
    awal(true); vcd(false, true, 1); bp(0, 1 | 1 << 4); xf(0x1009, {1}); xf(0x103F, {1}); xf(0x100E, {1, 1, 1, 1}); xf(0x1040, {5 << 7}); bp(0x40, 0);
    tahap(0, c4(15, 15, 15, 10), a3(7, 7, 7, 5), -1, 0, 0); kotak(0, 0, 640, 456, 0, 0xFF4040FF, true);
    bp(0x49, 0); bp(0x4A, 639 | 455 << 10); bp(0x4B, TB >> 5); bp(0x52, 1 << 9 | 1 << 11 | (4 & 7) << 4);
    tekstur(0, TB, 320, 228, 4); tahap(0, c4(15, 15, 15, 8), a3(7, 7, 7, 4), 0, 0, 0); kotak(40, 100, 250, 250, 0, 0xFFFFFFFF, true);
    gx_draw_done();
    memset(ram + TB, 0, 256); memset(ram + TB + 256, 255, 768);
    tekstur(0, TB, 32, 32, 1); kotak(350, 100, 250, 250, 0, 0xFFFFFFFF, true);
    hapus_dan_tampil(); ambil(dir + "/3_bekas_salinan.ppm");

    // susunan TEV, cahaya, dan koordinat acak; dipakai membandingkan dua versi perender (ACAK=nomor adegan)
    const char *acak = getenv("ACAK");
    uint32_t benih = 12345;
    auto r = [&](uint32_t n) { benih = benih * 1664525u + 1013904223u; return (benih >> 8) % n; };
    if (acak) {
        const int adegan = atoi(acak);
        benih += adegan * 7919;
        for (int k = 0; k < 8; k++) tekstur(k, k % 3 == 0 ? T0 : k % 3 == 1 ? T1 : T2, k % 3 ? 8 : 32, k % 3 ? 8 : 32, k % 3 == 0 ? 1 : k % 3 == 1 ? 5 : 14);
        for (int q = 0; q < 96; q++) {
            awal(true); vcd(true, true, 1);
            const uint32_t nt = 1 + r(adegan % 2 ? 6 : 2), nk = 1 + r(2), ntex = 1 + r(3), nind = adegan % 4 == 3 ? 1 : 0;
            bp(0, ntex | nk << 4 | (nt - 1) << 10 | nind << 16); xf(0x1009, {nk}); xf(0x103F, {ntex});
            const bool cahaya = r(2);
            auto kanal = [&] { return cahaya ? 2 | r(2) | r(2) << 6 | r(16) << 2 | r(3) << 7 | (r(3) == 0 ? 3u : r(2) * 2) << 9 : r(2); };
            xf(0x100E, {kanal(), kanal(), kanal(), kanal()});
            xf(0x100A, {r(0xFFFFFF) << 8 | r(256), r(0xFFFFFF) << 8 | r(256), r(0xFFFFFF) << 8 | r(256), r(0xFFFFFF) << 8 | r(256)});
            for (int l = 0; l < 4; l++) xf(uint16_t(0x603 + 16 * l), {r(0xFFFFFF) << 8 | r(256), b(1), b(0.1f), b(0.2f), b(1), b(0.001f), b(0), b(float(r(640))), b(-float(r(456))), b(300), b(0), b(0), b(1)});
            for (uint32_t k = 0; k < ntex; k++) xf(uint16_t(0x1040 + k), {(r(4) ? 5u : r(2)) << 7 | (r(8) == 0 ? 2u : 0) << 4 | r(2) << 1 | 4});
            const bool dual = r(4) == 0; xf(0x1012, {dual}); for (int k = 0; k < 3; k++) xf(uint16_t(0x1050 + k), {61u | r(2) << 8});
            xf(0x05F4, {b(1), 0, 0, 0, 0, b(1), 0, 0, 0, 0, b(1), b(0.5f)});
            for (int k = 0; k < 4; k++) { bp(0xE0 + 2 * k, r(256) | r(256) << 12); bp(0xE1 + 2 * k, r(256) | r(256) << 12); bp(0xE0 + 2 * k, r(256) | r(256) << 12 | 1 << 23); bp(0xE1 + 2 * k, r(256) | r(256) << 12 | 1 << 23); }
            for (uint32_t t = 0; t < nt; t++) {
                const uint32_t akhir_ = t + 1 == nt, out = akhir_ ? 0 : r(4), bias = r(8) == 0 ? 3 : r(3);
                uint32_t ce = r(16) << 12 | r(16) << 8 | r(16) << 4 | r(16) | bias << 16 | r(2) << 18 | (akhir_ || r(4) ? 1u : 0u) << 19 | r(4) << 20 | out << 22;
                uint32_t ae = r(4) | r(4) << 2 | r(8) << 13 | r(8) << 10 | r(8) << 7 | r(8) << 4 | (r(8) == 0 ? 3 : r(3)) << 16 | r(2) << 18 | (akhir_ || r(4) ? 1u : 0u) << 19 | r(4) << 20 | out << 22;
                tahap(int(t), ce, ae, r(4) ? int(r(8)) : -1, int(r(ntex)), int(r(nk)));
                bp(0x10 + t, nind && r(2) ? r(4) << 2 | r(8) << 4 | 1u << 9 | r(7) << 13 | r(7) << 16 | r(2) << 20 : 0);
            }
            for (uint32_t t = 0; t < 8; t++) bp(0xF6 + t, (t & 1 ? 14 : 4) | r(32) << 4 | r(32) << 9 | r(32) << 14 | r(32) << 19);
            bp(0x27, 1); bp(0x25, 0); bp(0x26, 0); bp(6, 200 | 30 << 11 | 1 << 22); bp(7, 20 | 180 << 11); bp(8, 1 << 22);
            bp(0x40, 0); bp(0xF3, (r(4) ? 63 : r(64)) << 16 | r(4) << 22 | r(256) << 8 | r(256));
            const uint32_t campur = r(4);
            bp(0x43, 1); bp(0x42, r(2) << 8 | r(256));
            bp(0x41, 0x18 | (campur ? 1u : 0u) | (campur == 1 ? 5u : r(8)) << 5 | (campur == 1 ? 4u : r(8)) << 8);
            const float x = float(q % 12) * 53, y = float(q / 12) * 57;
            u8(0x80); u16(4);
            const float pp[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (auto &v : pp) { f32(x + v[0] * 50); f32(y + v[1] * 54); f32(0); f32(v[0] - .5f); f32(v[1] - .5f); f32(.7f); u32(0x20C040FFu + uint32_t(v[0] * 200) * 0x1000000u + uint32_t(v[1] * 100)); f32(v[0]); f32(v[1]); }
        }
        hapus_dan_tampil(true); ambil(dir + "/" + "acak" + acak + ".ppm");
    }
    fflush(stdout); _exit(0);
}
