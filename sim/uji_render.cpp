// Uji renderer tanpa game: adegan GX kecil (segitiga, tekstur, campur, kedalaman, buang muka, hapus sebagian, salinan
// EFB, FXAA, FSR) digambar 12 frame dan disimpan sebagai PPM di logs/. Dibangun tools/uji_render.sh.
#include "dk.h"
#include "custom_textures.h"
#include <pthread.h>
#include <switch.h>
#include <memory>
#include <string>
#include "wiinx/format/gx/state.hpp"
#include "wiinx/format/gx/tev.hpp"
#include "wiinx/format/gx/vertex.hpp"
#include <cstdlib>

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

struct List {
    std::vector<uint8_t> bytes;
    void U8(uint32_t v) { bytes.push_back(static_cast<uint8_t>(v)); }
    void U16(uint32_t v) { U8(v >> 8), U8(v); }
    void U32(uint32_t v) { U16(v >> 16), U16(v); }
    void F32(float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, sizeof(bits));
        U32(bits);
    }
    void CP(uint8_t reg, uint32_t value) { U8(0x08), U8(reg), U32(value); }
    void BP(uint32_t reg, uint32_t value) { U8(0x61), U32(reg << 24 | value); }
    void XF(uint16_t address, std::initializer_list<uint32_t> words) {
        U8(0x10), U32(static_cast<uint32_t>(words.size() - 1) << 16 | address);
        for (uint32_t w : words) {
            U32(w);
        }
    }
    static uint32_t F(float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, sizeof(bits));
        return bits;
    }
    void Vertex(float x, float y, uint8_t r, uint8_t g, uint8_t b) {
        F32(x), F32(y), F32(0.0f);
        U8(r), U8(g), U8(b), U8(255);
    }
};

// GX set up as GXInit and a 2D overlay would leave it, in the hardware's terms
List Setup() {
    List l;
    l.CP(0x50, 1u << 9 | 1u << 13);                   // position and colour 0, direct
    l.CP(0x60, 0);
    l.CP(0x70, 1u | 4u << 1 | 1u << 13 | 5u << 14);   // table 0: XYZ f32, RGBA8
    // XF: one channel, unlit, from the vertex colour; position matrix 0 the identity
    l.XF(0x1009, {1});
    l.XF(0x100E, {1u});  // colour 0: material from the vertex
    l.XF(0x1010, {1u});  // alpha 0
    l.XF(0x0000, {List::F(1), 0, 0, 0, 0, List::F(1), 0, 0, 0, 0, List::F(1), 0});
    l.XF(0x1018, {0});   // matrix index A: position matrix 0
    // an orthographic projection over 640x480, y down, z 0..1
    l.XF(0x1020, {List::F(2.0f / 640), List::F(-1.0f), List::F(-2.0f / 480), List::F(1.0f), List::F(-1.0f),
                  List::F(-1.0f), 1});
    // the viewport: the whole 640x480 EFB
    l.XF(0x101A, {List::F(320), List::F(-240), List::F(16777215), List::F(320 + 342), List::F(240 + 342),
                  List::F(16777215)});
    l.XF(0x103F, {0});   // no texgens
    // BP: no texgens, one channel, one stage, no culling
    l.BP(0x00, 0u | 1u << 4 | 0u << 10 | 0u << 14);
    // stage 0 passes the rasterised colour: colour d RASC, alpha d RASA, clamped, into PREV
    l.BP(0xC0, 15u << 12 | 15u << 8 | 15u << 4 | 10u | 1u << 19);
    l.BP(0xC1, 7u << 13 | 7u << 10 | 7u << 7 | 5u << 4 | 1u << 19);
    l.BP(0x28, 7u << 3 | 0u << 6 | 0u << 7);  // no texture, channel COLOR0A0
    l.BP(0x40, 0);                            // no depth test
    l.BP(0x41, 1u << 3 | 1u << 4);            // no blending; colour and alpha written
    l.BP(0xF3, 7u << 16 | 7u << 19);          // alpha test always passes
    return l;
}

}  // namespace


using namespace dol::dk;

// ---- yang biasanya disediakan game
static uint32_t g_opsi = 0;
extern "C" uint32_t WiinxPortMenuGraphicsOptions() { return g_opsi; }
void SwitchBootLogExternal(const char*) noexcept {}
namespace custom_textures {
void Configure(bool, bool) {}
bool Enabled() { return false; }
std::string Name(const uint8_t*, size_t, uint32_t, uint32_t, uint32_t, bool, const uint8_t*, uint32_t) { return {}; }
std::shared_ptr<const Image> Find(const std::string&) { return nullptr; }
}  // namespace custom_textures

static void Simpan(const char* nama, const Texture& t, uint32_t w, uint32_t h) {
  const uint32_t stride = align_up(w * 4, 256);
  Buffer b = create_buffer(stride * h, true);
  dkCmdBufBarrier(commands(), DkBarrier_Full, 0);
  copy_texture_to_buffer(t, 0, DkImageRect{0, 0, 0, w, h, 1}, b, 0, stride);
  dkCmdBufBarrier(commands(), DkBarrier_Full, 0);
  submit(); wait_idle();
  FILE* f = fopen((std::string("sdmc:/switch/Inazuma-Switch/logs/") + nama).c_str(), "wb"); fprintf(f, "P6 %u %u 255\n", w, h);
  for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) fwrite((uint8_t*)b.cpu() + y * stride + x * 4, 1, 3, f);
  fclose(f); destroy(b);
}
static void* Jalan(void*) {
    if (!initialize() || !initialize_screen(DkImageFormat_RGBA8_Unorm)) return nullptr;
    List frame = Setup();
    frame.U8(0x90);  // GX_TRIANGLES, table 0
    frame.U16(3);
    frame.Vertex(120, 360, 255, 32, 32);
    frame.Vertex(320, 80, 32, 255, 32);
    frame.Vertex(520, 360, 32, 32, 255);
    frame.U8(0x80);  // GX_QUADS
    frame.U16(4);
    frame.Vertex(40, 400, 255, 140, 0);
    frame.Vertex(40, 460, 255, 140, 0);
    frame.Vertex(200, 460, 140, 0, 255);
    frame.Vertex(200, 400, 140, 0, 255);

    // a textured quad: an 8x8 RGB565 checkerboard at (fake) 0x00100000, repeated
    // four times each way, modulated by the vertex colour
    static std::vector<uint8_t> memory(0x200);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            // RGB565 tiles are 4x4: tile (x/4, y/4), texel (x%4, y%4)
            const int tile = (y / 4) * 2 + (x / 4);
            const int at = tile * 32 + ((y % 4) * 4 + (x % 4)) * 2;
            const uint16_t texel = ((x + y) & 1) ? 0xF800 : 0xFFFF;  // red or white
            memory[at] = static_cast<uint8_t>(texel >> 8);
            memory[at + 1] = static_cast<uint8_t>(texel);
        }
    }
    const wiinx::gx::CommandProcessor::Memory guest = [](uint32_t address, uint32_t size) -> const uint8_t* {
        address &= 0x3FFFFFFF;
        return address >= 0x00100000 && address + size <= 0x00100000 + memory.size() ? memory.data() + (address - 0x00100000)
                                                                                    : nullptr;
    };
    frame.CP(0x60, 1u);                                          // TEX0 direct
    frame.CP(0x70, 1u | 4u << 1 | 1u << 13 | 5u << 14 | 1u << 21 | 4u << 22);  // + TEX0 ST f32
    frame.XF(0x103F, {1});                                       // one texgen
    frame.XF(0x1040, {0u | 5u << 7});                            // 2x4 from TEX0 (row 5)
    frame.XF(0x1050, {61u});                                     // no post matrix
    frame.XF(0x1018, {0u | 60u << 6});                           // texgen 0: the identity
    frame.BP(0x00, 1u | 1u << 4 | 0u << 10);                     // one texgen, one channel, one stage
    frame.BP(0xC0, 15u << 12 | 8u << 8 | 10u << 4 | 15u | 1u << 19);  // TEXC * RASC
    frame.BP(0xC1, 7u << 13 | 4u << 10 | 5u << 7 | 7u << 4 | 1u << 19);  // TEXA * RASA
    frame.BP(0x28, 0u | 0u << 3 | 1u << 6 | 0u << 7);            // map 0, coordinate 0, COLOR0A0
    frame.BP(0x80, 1u | 1u << 2);                                // repeat both ways, nearest
    frame.BP(0x84, 0);
    frame.BP(0x88, 7u | 7u << 10 | 4u << 20);                    // 8x8 RGB565
    frame.BP(0x94, 0x00100000u >> 5);
    frame.U8(0x80);
    frame.U16(4);
    const float quad[4][4] = {{400, 200, 0, 0}, {400, 440, 0, 4}, {600, 440, 4, 4}, {600, 200, 4, 0}};
    const uint8_t tint[4][3] = {{255, 255, 255}, {255, 255, 128}, {128, 255, 255}, {255, 255, 255}};
    for (int v = 0; v < 4; ++v) {
        frame.Vertex(quad[v][0], quad[v][1], tint[v][0], tint[v][1], tint[v][2]);
        frame.F32(quad[v][2]), frame.F32(quad[v][3]);
    }


    // tambahan: garis tebal, titik besar, kipas, strip, campur, urutan muka, kedalaman, hapus sebagian
    List plain = Setup();
    auto kotak = [&](List& l, float x, float y, float w, float h, float z, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
      l.U8(0x80); l.U16(4);
      const float c[4][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
      for (auto& p : c) { l.F32(p[0]); l.F32(p[1]); l.F32(z); l.U8(r); l.U8(g); l.U8(b); l.U8(a); }
    };
    plain.BP(0x22, 48u | 96u << 8);
    plain.U8(0xA8); plain.U16(2); plain.Vertex(20, 20, 255, 255, 0); plain.Vertex(120, 60, 0, 255, 255);
    plain.U8(0xB8); plain.U16(2); plain.Vertex(160, 40, 255, 0, 255); plain.Vertex(200, 40, 0, 255, 0);
    plain.U8(0xA0); plain.U16(5); plain.Vertex(300, 40, 255, 255, 255); plain.Vertex(260, 60, 255, 0, 0); plain.Vertex(260, 15, 0, 255, 0); plain.Vertex(340, 15, 0, 0, 255); plain.Vertex(340, 60, 255, 255, 0);
    // campur alfa di atas segitiga; lalu mode kurang
    plain.BP(0x41, 1u | 1u << 3 | 4u << 8 | 5u << 5);
    kotak(plain, 260, 200, 120, 60, 0, 255, 255, 255, 128);
    plain.BP(0x41, 1u | 1u << 11 | 1u << 3); kotak(plain, 260, 280, 120, 40, 0, 0, 255, 0, 255);
    plain.BP(0x41, 1u << 1 | 1u << 3 | 6u << 12); kotak(plain, 260, 340, 120, 20, 0, 255, 255, 255, 255);
    plain.BP(0x41, 1u << 3 | 1u << 4);
    // buang muka: searah jarum jam = depan GX. cull 2 = belakang dibuang -> terlihat; cull 1 = depan dibuang -> tidak
    plain.BP(0x00, 1u << 4 | 2u << 14); kotak(plain, 420, 20, 40, 40, 0, 0, 255, 0, 255);
    plain.BP(0x00, 1u << 4 | 1u << 14); kotak(plain, 480, 20, 40, 40, 0, 255, 0, 0, 255);
    // (GX_CULL di BP dibalik: 1 = belakang, 2 = depan di perangkat keras lama; hasilnya dilihat di gambar)
    plain.BP(0x00, 1u << 4);
    plain.BP(0x40, 1u | 3u << 1 | 1u << 4);  // LEQUAL, tulis
    kotak(plain, 540, 20, 40, 40, -0.3f, 0, 0, 255, 255); kotak(plain, 560, 40, 40, 40, -0.6f, 255, 128, 0, 255);
    plain.BP(0x40, 0);

    uint32_t w0, h0; screen_size(&w0, &h0);
    const uint32_t W = 1280, H = 960;
    Texture efb = create_texture(DkImageFormat_RGBA8_Unorm, 1920, 1188, 1, 1, 1, TextureRender);
    Texture z = create_texture(DkImageFormat_Z24S8, 1920, 1188, 1, 1, 1, TextureRender);
    TextureView ev = make_view(efb), zv = make_view(z);
    for (int n = 0; n < 12; n++) {
      if (n == 8) g_opsi = 0x200000u; // TEV cepat
      if (n == 9) g_opsi = 0x200u | 2u << 10; if (n == 10) g_opsi = 0x1000u;
      ColorTarget c; c.view = &ev; c.clear = true; c.clear_color[0] = .05f; c.clear_color[1] = .1f; c.clear_color[2] = .35f; c.clear_color[3] = 1;
      DepthTarget d; d.view = &zv; d.clear_depth = d.clear_stencil = true;
      uint32_t w, h; begin_pass(&c, 1, &d, &w, &h); gx_rebind_all();
      wiinx::gx::State state; unsigned ok = 0, no = 0;
      wiinx::gx::CommandProcessor cp(state, guest, [&](const wiinx::gx::Draw& x) { (draw_gx(state, x, W, H, guest) ? ok : no)++; });
      const size_t r1 = cp.Run(frame.bytes.data(), frame.bytes.size()), r2 = cp.Run(plain.bytes.data(), plain.bytes.size());
      if (n == 0) log("%zu/%zu %zu/%zu, digambar %u, ditolak %u", r1, frame.bytes.size(), r2, plain.bytes.size(), ok, no);
      const DkScissor s{40, 40 + 300, 100, 60}; dkCmdBufSetScissors(commands(), 0, &s, 1);
      dkCmdBufClearColorFloat(commands(), 0, DkColorMask_RGB, 1, 0, 1, 0);
      end_pass();
      const float taps[3] = {0.25f, 0.5f, 0.25f};
      efb_copy(0x00200000, 320, 240, efb, ev, zv, DkImageRect{0, 0, 0, W, H, 1}, guest, n % 2 ? 0x16 : 6, true, taps, 2);
      if (n == 0) Simpan("efb.ppm", efb, W, H);
      if (n == 8) Simpan("efb_cepat.ppm", efb, W, H);
      Texture& layar = acquire_screen(); TextureView lv = make_view(layar);
      if (!post_present(ev, W, H, efb.width, efb.height, lv, layar.width, layar.height))
        copy_texture(efb, 0, DkImageRect{0, 0, 0, W, H, 1}, layar, 0, DkImageRect{0, 0, 0, layar.width, layar.height, 1}, true);
      if (n == 5 || n == 7 || n == 9 || n == 10) { char p[40]; snprintf(p, 40, "layar%d.ppm", n); Simpan(p, layar, layar.width, layar.height); }
      present(); gx_frame_done();
    }
    shutdown();
    log("uji selesai");
    return nullptr;
}

int main() {
    std::freopen("sdmc:/switch/Inazuma-Switch/logs/uji.log", "w", stderr);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 8 << 20);
    pthread_t t;
    if (pthread_create(&t, &a, Jalan, nullptr) == 0) pthread_join(t, nullptr);
    return 0;
}
