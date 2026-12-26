// Satu frame dari pengurai GX (CPU) ke perender (GPU): data vertex, isi register, dan daftar perintah berurutan.
#pragma once
#include <array>
#include <memory>
#include <stdint.h>
#include <vector>

// vector yang tidak menolkan isi barunya: langsung ditimpa, dan ukurannya bisa jutaan byte tiap frame
template <class T> struct TanpaNol : std::allocator<T> {
    template <class U> struct rebind { using other = TanpaNol<U>; };
    TanpaNol() = default;
    template <class U> TanpaNol(const TanpaNol<U> &) {}
    template <class U> void construct(U *) {}
    template <class U, class... A> void construct(U *p, A &&...a) { ::new ((void *)p) U(std::forward<A>(a)...); }
};
template <class T> using Tampung = std::vector<T, TanpaNol<T>>;

struct GxTexture {
    uint64_t id;
    int w, h, tingkat;              // tingkat = jumlah mipmap
    uint32_t alamat, format;        // di memori game (untuk pelacakan)
    bool bc1;                       // CMPR disimpan sebagai BC1, selebihnya RGBA8
    std::vector<uint8_t> px;        // semua tingkat berurutan
};

// register yang menentukan isi shader (runtime/shader_gx.cpp)
constexpr int GX_SPEK_VERT = 24, GX_SPEK_FRAG = 87, GX_SPEK = GX_SPEK_VERT + GX_SPEK_FRAG;
// Semua yang menentukan pipeline. Yang tidak dipakai harus nol agar pipeline yang sama tidak dibuat dua kali.
struct GxPipe {
    uint32_t spek[GX_SPEK];         // [0..23] XF, [24..] TEV (dinomori mulai 32)
    uint32_t vfmt;                  // bit 0 normal, 1 warna 0, 2 warna 1, 3 indeks matriks, 4-7 jumlah uv
    uint32_t stride;
    uint32_t campur;                // bit 0 aktif, 1-3 sumber, 4-6 tujuan, 7 kurang, 8 tulis warna, 9 tulis alfa, 10 alfa sumber dari keluaran kedua
    uint32_t dalam;                 // bit 0 uji, 1-3 fungsi, 4 tulis
    uint32_t bentuk;                // 0 segitiga, 1 garis, 2 titik; bit 4-5 sisi yang dibuang
    bool operator==(const GxPipe &o) const { return __builtin_memcmp(this, &o, sizeof *this) == 0; }
};
struct GxBind {
    std::shared_ptr<const GxTexture> tex;
    uint32_t salinan = 0;           // != 0: hasil salinan EFB dengan kunci ini
    uint32_t sampler = 0;           // bit 0-1 ulang s, 2-3 ulang t, 4 mag, 5 min, 6-7 mip, 8-15 lod min, 16-23 lod maks, 24-31 bias
};
enum GxJenis : uint8_t { GX_GAMBAR, GX_SALIN, GX_HAPUS, GX_TAMPIL };
struct GxPerintah {
    GxJenis jenis;
    // GX_GAMBAR
    uint32_t pipa, indeks, jumlah, vertex, xf, tev;    // nomor pipeline frame; offset indeks; offset byte vertex/register
    int16_t gunting[4];                                // x, y, lebar, tinggi (piksel EFB)
    std::array<GxBind, 8> ikat;
    // GX_SALIN: EFB -> tekstur; GX_TAMPIL: EFB -> layar
    uint32_t kunci, format;
    int16_t asal[4], w, h;
    // GX_HAPUS
    uint32_t warna, bagian;                            // 0xAABBGGRR; bit 0 warna, 1 alfa, 2 kedalaman
    float kedalaman;
};
struct GxFrame {
    Tampung<uint8_t> vertex, reg;                      // reg: blok UBO, tiap blok rata 256 byte
    Tampung<uint16_t> indeks;
    std::vector<GxPipe> pipa;
    std::vector<GxPerintah> perintah;
    bool kosong() const { return perintah.empty(); }
    void bersih() { vertex.clear(); reg.clear(); indeks.clear(); pipa.clear(); perintah.clear(); }
};
bool gx_take_frame(GxFrame &out);
