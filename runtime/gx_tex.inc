// Tekstur GX: decode, cache, dan salinan EFB. Disertakan dari gx.cpp.
uint16_t tlut[1024 * 16];
uint32_t frame_no = 1;
uint64_t next_id = 1;

const uint8_t *phys(uint32_t a, uint32_t len) { return guest_ptr(0x80000000u | (a & 0x1FFFFFFF), len); }
uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | (g << 8) | (b << 16) | (a << 24); }

void load_tlut(uint32_t data) {
    const uint32_t at = (data & 0x3FF) * 16, count = ((data >> 10) & 0x7FF) * 16;
    const uint8_t *p = phys((bpreg[0x64] & 0xFFFFFF) << 5, count * 2);
    for (uint32_t i = 0; p && i < count && at + i < 1024 * 16; i++) tlut[at + i] = be16(p + 2 * i);
}
uint32_t c565(uint32_t v) {
    const uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return rgba((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 255);
}
uint32_t c5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t c5a3(uint32_t v) {
    if (v & 0x8000) return rgba(c5((v >> 10) & 31), c5((v >> 5) & 31), c5(v & 31), 255);
    const uint32_t a = (v >> 12) & 7;
    return rgba(((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17, (a << 5) | (a << 2) | (a >> 1));
}
struct Blok { int w, h, bpp; };
Blok blok(uint32_t fmt) {
    switch (fmt) {
    case 0: case 8: case 14: return {8, 8, 4};
    case 1: case 2: case 9: return {8, 4, 8};
    case 6: return {4, 4, 32};
    default: return {4, 4, 16};
    }
}
bool format_ada(uint32_t fmt) { return fmt <= 6 || (fmt >= 8 && fmt <= 10) || fmt == 14; }
uint32_t ukuran_gx(uint32_t fmt, int w, int h) {
    const Blok b = blok(fmt);
    return uint32_t((w + b.w - 1) / b.w) * uint32_t((h + b.h - 1) / b.h) * uint32_t(b.w * b.h * b.bpp / 8);
}

// CMPR = blok 8x8 berisi empat blok DXT1 berurutan big-endian; BC1 cukup dibalik urutan byte dan bitnya
void cmpr(const uint8_t *src, int w, int h, uint8_t *out) {
    const int bx = (w + 3) / 4, by = (h + 3) / 4;
    for (int y = 0; y < by; y += 2)
        for (int x = 0; x < bx; x += 2)
            for (int s = 0; s < 4; s++, src += 8) {
                const int px = x + (s & 1), py = y + (s >> 1);
                if (px >= bx || py >= by) continue;
                uint8_t *o = out + size_t(py * bx + px) * 8;
                o[0] = src[1]; o[1] = src[0]; o[2] = src[3]; o[3] = src[2];
                for (int i = 0; i < 4; i++) {
                    const uint8_t v = src[4 + i];
                    o[4 + i] = uint8_t((v >> 6) | ((v >> 2) & 0x0C) | ((v << 2) & 0x30) | (v << 6));
                }
            }
}
// CMPR yang ukurannya bukan kelipatan empat diurai penuh
void cmpr_rgba(const uint8_t *src, int w, int h, uint32_t *out) {
    for (int y = 0; y < h; y += 8)
        for (int x = 0; x < w; x += 8)
            for (int s = 0; s < 4; s++, src += 8) {
                const uint32_t a = be16(src), c = be16(src + 2), bits = be32(src + 4);
                uint32_t col[4] = {c565(a), c565(c), 0, 0};
                for (int k = 0; k < 24; k += 8) {
                    const uint32_t p = (col[0] >> k) & 255, q = (col[1] >> k) & 255;
                    col[2] |= (a > c ? (2 * p + q) / 3 : (p + q) / 2) << k;
                    col[3] |= (a > c ? (p + 2 * q) / 3 : (p + q) / 2) << k;
                }
                col[2] |= 0xFF000000u;
                if (a > c) col[3] |= 0xFF000000u;
                for (int i = 0; i < 16; i++) {
                    const int px = x + (s & 1) * 4 + i % 4, py = y + (s >> 1) * 4 + i / 4;
                    if (px < w && py < h) out[size_t(py) * w + px] = col[(bits >> (30 - 2 * i)) & 3];
                }
            }
}
template <class F> void urai(const uint8_t *src, int w, int h, Blok b, uint32_t *out, F warna) {
    const int bytes = b.w * b.h * b.bpp / 8;
    for (int y = 0; y < h; y += b.h)
        for (int x = 0; x < w; x += b.w, src += bytes)
            for (int i = 0; i < b.w * b.h; i++) {
                const int px = x + i % b.w, py = y + i / b.w;
                if (px < w && py < h) out[size_t(py) * w + px] = warna(src, i);
            }
}
void decode(const uint8_t *src, uint32_t fmt, int w, int h, uint32_t tlutreg, uint32_t *out) {
    const Blok b = blok(fmt);
    const uint32_t tl = (tlutreg & 0x3FF) * 16, tf = (tlutreg >> 10) & 3;
    auto lut = [&](uint32_t i) {
        const uint32_t v = tlut[(tl + i) % (1024 * 16)];
        return tf == 0 ? rgba(v & 255, v & 255, v & 255, v >> 8) : tf == 1 ? c565(v) : c5a3(v);
    };
    auto n4 = [](const uint8_t *s, int i) -> uint32_t { return (i & 1) ? s[i / 2] & 15 : s[i / 2] >> 4; };
    switch (fmt) {
    case 0: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return n4(s, i) * 0x11111111u; }); break;
    case 1: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return s[i] * 0x01010101u; }); break;
    case 2: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return (s[i] & 15) * 0x111111u | uint32_t(s[i] >> 4) * 0x11000000u; }); break;
    case 3: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return s[2 * i + 1] * 0x010101u | uint32_t(s[2 * i]) << 24; }); break;
    case 4: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return c565(be16(s + 2 * i)); }); break;
    case 5: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return c5a3(be16(s + 2 * i)); }); break;
    case 6: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return rgba(s[2 * i + 1], s[32 + 2 * i], s[33 + 2 * i], s[2 * i]); }); break;
    case 8: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return lut(n4(s, i)); }); break;
    case 9: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return lut(s[i]); }); break;
    case 10: urai(src, w, h, b, out, [&](const uint8_t *s, int i) { return lut(be16(s + 2 * i) & 0x3FFF); }); break;
    case 14: cmpr_rgba(src, w, h, out); break;
    }
}

// Sidik isi tekstur, dihitung ulang tiap frame untuk semua tekstur yang dipakai. Empat jalur terpisah agar
// CPU bisa mengerjakannya berbarengan (rantai tunggal menunggu tiap perkalian selesai).
uint64_t hash_bytes(uint64_t h, const uint8_t *p, size_t n) {
#ifdef __ARM_FEATURE_CRC32
    // instruksi CRC32 Cortex-A57 sekitar tiga kali lebih cepat daripada perkalian 64 bit
    if (n >= 32) {
        uint32_t a = uint32_t(h), b = uint32_t(h >> 32), c = a + 1, d = b + 1;
        for (; n >= 32; p += 32, n -= 32) {
            uint64_t v[4]; memcpy(v, p, 32);
            a = __crc32cd(a, v[0]); b = __crc32cd(b, v[1]); c = __crc32cd(c, v[2]); d = __crc32cd(d, v[3]);
        }
        h = ((uint64_t(a) << 32 | b) * 0x100000001B3ull) ^ (uint64_t(c) << 32 | d);
    }
#endif
    if (n >= 32) {
        uint64_t a = h, b = h + 1, c = h + 2, d = h + 3;
        for (; n >= 32; p += 32, n -= 32) {
            uint64_t v[4]; memcpy(v, p, 32);
            a = (a ^ v[0]) * 0x100000001B3ull; a ^= a >> 29;
            b = (b ^ v[1]) * 0x100000001B3ull; b ^= b >> 29;
            c = (c ^ v[2]) * 0x100000001B3ull; c ^= c >> 29;
            d = (d ^ v[3]) * 0x100000001B3ull; d ^= d >> 29;
        }
        h = ((((a * 0x100000001B3ull) ^ b) * 0x100000001B3ull ^ c) * 0x100000001B3ull) ^ d;
    }
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29; }
    for (; n; p++, n--) h = (h ^ *p) * 0x100000001B3ull;
    return h;
}

// Cache: di-decode ulang (dan diunggah ulang ke GPU) hanya bila isi sumbernya berubah.
struct Cached { uint64_t hash = 0, contoh = 0; uint32_t checked = 0, tetap = 0; std::shared_ptr<const GxTexture> tex; };
std::map<std::pair<uint64_t, uint64_t>, Cached> textures;

// Salinan EFB: gambarnya hanya ada di GPU. Kuncinya alamat; berlaku selama game tidak menulis tekstur lain di sana.
struct Salinan { uint32_t kunci; uint64_t cap; int w, h; };
std::map<uint32_t, Salinan> efb_copies;
uint64_t efb_stamp(uint32_t addr) {
    const uint8_t *p = phys(addr, 256);
    return p ? hash_bytes(0xCBF29CE484222325ull, p, 256) : 0;
}
// Di Wii salinan menimpa RAM. Tanda unik di blok pertamanya menggantikan itu: tekstur yang kemudian dimuat di alamat
// sama pasti menghapus tandanya, juga bila awalnya nol semua (tulisan babak) persis seperti isi RAM sebelum disalin.
void tandai_salinan(uint32_t addr) {
    if (uint8_t *p = const_cast<uint8_t *>(phys(addr, 32))) {
        const uint32_t tanda[8] = {0x4E4C4153, addr, ~addr, 0x5A5A5A5A, 0xA5A5A5A5, addr * 0x9E3779B1u, 0x53414C4E, addr ^ 0x13579BDF};
        memcpy(p, tanda, 32);
    }
}
const Salinan *from_efb_copy(uint32_t addr) {
    const auto it = efb_copies.find(addr);
    if (it == efb_copies.end()) return nullptr;
    if (it->second.cap == efb_stamp(addr)) return &it->second;
    efb_copies.erase(it);   // memorinya sudah dipakai untuk tekstur lain
    return nullptr;
}

uint32_t tex_reg(uint32_t dasar, uint32_t map) { return bpreg[dasar + (map & 3) + (map & 4 ? 0x20 : 0)]; }
void tex_size(uint32_t map, int &w, int &h) {
    const uint32_t info = tex_reg(0x88, map);
    w = int(info & 0x3FF) + 1;
    h = int((info >> 10) & 0x3FF) + 1;
}

std::shared_ptr<const GxTexture> texture(uint32_t map) {
    const uint32_t info = tex_reg(0x88, map), addr = (tex_reg(0x94, map) & 0xFFFFFF) << 5, fmt = (info >> 20) & 15;
    const uint32_t tl = tex_reg(0x98, map), mode0 = tex_reg(0x80, map), mode1 = tex_reg(0x84, map);
    if (!format_ada(fmt)) {
        static uint32_t kali;
        if (kali++ < 10) host_log("[gx] format tekstur %u belum ada", fmt);
        return nullptr;
    }
    const bool indexed = fmt >= 8 && fmt <= 10;
    const int w = int(info & 0x3FF) + 1, h = int((info >> 10) & 0x3FF) + 1;
    int tingkat = 1;
    if ((mode0 >> 5) & 3) {   // penyaring mip aktif
        const int maks = int(((mode1 >> 8) & 255) + 15) / 16;
        while (tingkat <= maks && ((w >> tingkat) || (h >> tingkat))) tingkat++;
    }
    const std::pair<uint64_t, uint64_t> key{uint64_t(addr) << 32 | (info & 0xFFFFFF), uint64_t(tingkat) << 32 | (indexed ? tl & 0xFFFFF : 0)};
    Cached &c = textures[key];
    if (c.checked == frame_no) return c.tex;
    c.checked = frame_no;
    uint32_t bytes = 0;
    for (int i = 0; i < tingkat; i++) bytes += ukuran_gx(fmt, std::max(1, w >> i), std::max(1, h >> i));
    const uint8_t *src = phys(addr, bytes);
    if (!src) { c.tex.reset(); return nullptr; }
    // Tekstur yang sudah lama tidak berubah cukup diperiksa seperempatnya; seluruhnya tiap 8 frame.
    uint64_t contoh = 0xCBF29CE484222325ull;
    if (!indexed && bytes >= 4096) {
        for (uint32_t i = 0; i + 64 <= bytes; i += 256) contoh = hash_bytes(contoh, src + i, 64);
        if (c.tex && c.tetap >= 16 && contoh == c.contoh && ((frame_no + (addr >> 12)) & 7)) return c.tex;
    }
    c.contoh = contoh;
    uint64_t hash = hash_bytes(0xCBF29CE484222325ull, src, bytes);
    if (indexed) {
        const uint32_t at = (tl & 0x3FF) * 16, n = fmt == 8 ? 16 : fmt == 9 ? 256 : 16384;
        hash = hash_bytes(hash, reinterpret_cast<const uint8_t *>(tlut + at), 2 * std::min<uint32_t>(n, 1024 * 16 - at));
    }
    if (c.tex && hash == c.hash) { c.tetap++; return c.tex; }
    c.tetap = 0;
    c.hash = hash;
    auto t = std::make_shared<GxTexture>();
    t->id = next_id++;
    t->w = w; t->h = h; t->tingkat = tingkat; t->alamat = addr; t->format = fmt;
    t->bc1 = fmt == 14 && !(w & 3) && !(h & 3);
    size_t total = 0;
    auto isi = [&](int i) { const int a = std::max(1, w >> i), b = std::max(1, h >> i);
        return t->bc1 ? size_t((a + 3) / 4) * ((b + 3) / 4) * 8 : size_t(a) * b * 4; };
    for (int i = 0; i < tingkat; i++) total += isi(i);
    t->px.resize(total);
    uint8_t *out = t->px.data();
    for (int i = 0; i < tingkat; i++) {
        const int a = std::max(1, w >> i), b = std::max(1, h >> i);
        if (t->bc1) cmpr(src, a, b, out);
        else decode(src, fmt, a, b, tl, reinterpret_cast<uint32_t *>(out));
        src += ukuran_gx(fmt, a, b);
        out += isi(i);
    }
    c.tex = t;
    return c.tex;
}
void tex_rapikan() {   // buang tekstur yang 300 frame tidak dipakai
    if (frame_no % 64) return;
    for (auto it = textures.begin(); it != textures.end();)
        it = frame_no - it->second.checked > 300 ? textures.erase(it) : std::next(it);
}
uint32_t sampler_bits(uint32_t map) {
    const uint32_t m0 = tex_reg(0x80, map), m1 = tex_reg(0x84, map);
    const uint32_t min = (m0 >> 5) & 7, mip = min & 3;
    const uint32_t bias = mip ? ((m0 >> 9) & 255) : 0;
    return (m0 & 15) | ((m0 >> 4) & 1) << 4 | ((min >> 2) & 1) << 5 | mip << 6 | (mip ? (m1 & 255) << 8 | ((m1 >> 8) & 255) << 16 : 0) | bias << 24;
}
