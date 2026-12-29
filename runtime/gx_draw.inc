// Perintah gambar GX -> daftar perintah GPU: vertex dibaca ke bentuk tetap, register XF/TEV dirangkum jadi blok
// UBO dan kunci pipeline. Transformasi, cahaya, dan TEV dikerjakan shader. Disertakan dari gx.cpp.
uint32_t xf[0x1060], arr_base[16], arr_stride[16];
int32_t tevraw[8][4];              // [0-3] register PREV..C2, [4-7] konstanta K0-K3 (r, g, b, a)
bool ubah_xf = true, ubah_bp = true;   // ada register yang nilainya berubah sejak perintah gambar terakhir
GxFrame g_build, g_ready;          // sedang disusun / siap diambil thread tampilan
bool g_has_ready;
pthread_mutex_t front_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t front_cond = PTHREAD_COND_INITIALIZER;
uint64_t g_tunggu_layar;           // lama pengurai menunggu frame sebelumnya diambil GPU

float xff(uint32_t a) { float f; memcpy(&f, &xf[a], 4); return f; }

void xf_write(uint32_t a, uint32_t v) {
    if (a >= 0x1060 || xf[a] == v) return;
    xf[a] = v;
    ubah_xf = true;
}
void xf_indexed(int array, uint32_t cmd) {
    const uint32_t index = cmd >> 16, len = ((cmd >> 12) & 0xF) + 1, at = cmd & 0xFFF;
    const uint8_t *p = phys(arr_base[array] + index * arr_stride[array], len * 4);
    for (uint32_t i = 0; p && i < len; i++) xf_write(at + i, be32(p + 4 * i));
}
void tev_register(uint32_t reg, uint32_t data) {
    int32_t *r = tevraw[((data >> 23) & 1) * 4 + ((reg >> 1) & 3)];
    auto s11 = [](uint32_t v) { return int32_t(v << 21) >> 21; };
    const int i = reg & 1 ? 2 : 0, j = reg & 1 ? 1 : 3;
    const int32_t a = s11(data), b = s11(data >> 12);
    if (r[i] == a && r[j] == b) return;
    r[i] = a; r[j] = b;
    ubah_bp = true;
}

// ---------------- blok register untuk shader ----------------
// blok yang isinya sama dengan blok sejenis sebelumnya di frame ini dipakai ulang
struct Lalu { bool ada; uint32_t at; } g_xf_lalu, g_tev_lalu;
uint32_t taruh(const void *p, size_t n, Lalu &l) {
    if (l.ada && !memcmp(g_build.reg.data() + l.at, p, n)) return l.at;
    const size_t at = g_build.reg.size();
    g_build.reg.resize(at + ((n + 255) & ~size_t(255)));
    memcpy(g_build.reg.data() + at, p, n);
    l = {true, uint32_t(at)};
    return uint32_t(at);
}
void warna4(float *o, uint32_t v) { for (int i = 0; i < 4; i++) o[i] = float(v >> (24 - 8 * i) & 255) / 255.0f; }

uint32_t blok_xf() {
    static BlokXf b;
    memcpy(b.pos, xf, sizeof b.pos);
    for (int i = 0; i < 32; i++) memcpy(b.nrm[i], &xf[0x400 + i * 3], 12);
    memcpy(b.post, &xf[0x500], sizeof b.post);
    for (int i = 0; i < 8; i++) {
        const uint32_t at = 0x600 + i * 16;
        warna4(b.lampu[i].warna, xf[at + 3]);
        memcpy(b.lampu[i].cosatt, &xf[at + 4], 12);
        memcpy(b.lampu[i].distatt, &xf[at + 7], 12);
        memcpy(b.lampu[i].pos, &xf[at + 10], 12);
        memcpy(b.lampu[i].dir, &xf[at + 13], 12);
    }
    for (int i = 0; i < 2; i++) { warna4(b.amb[i], xf[0x100A + i]); warna4(b.mat[i], xf[0x100C + i]); }
    for (int i = 0; i < 4; i++) b.proj[i] = xff(0x1020 + i);
    b.projz[0] = xff(0x1024); b.projz[1] = xff(0x1025); b.projz[2] = float(xf[0x1026] & 1);
    const float ox = float((bpreg[0x59] & 0x3FF) * 2), oy = float(((bpreg[0x59] >> 10) & 0x3FF) * 2);
    b.vp[0] = xff(0x101A); b.vp[1] = xff(0x101B); b.vp[2] = xff(0x101D) - ox; b.vp[3] = xff(0x101E) - oy;
    b.vpz[0] = xff(0x101C) / 16777216.0f; b.vpz[1] = xff(0x101F) / 16777216.0f; b.vpz[2] = GX_WIDTH; b.vpz[3] = GX_HEIGHT;
    b.mtx[0] = xf[0x1018]; b.mtx[1] = xf[0x1019];
    return taruh(&b, sizeof b, g_xf_lalu);
}
float float20(uint32_t v) {        // bilangan 20 bit register kabut
    const uint32_t bits = ((v >> 19) & 1) << 31 | ((v >> 11) & 255) << 23 | (v & 0x7FF) << 12;
    float f; memcpy(&f, &bits, 4); return f;
}
uint32_t blok_tev() {
    static BlokTev b;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++) {
            b.reg0[i][k] = float(tevraw[i][k]) / 255.0f;
            b.reg8[i][k] = float(tevraw[i][k] & 255) / 255.0f;
            b.konst[i][k] = float(tevraw[4 + i][k] & 255) / 255.0f;
        }
    float koord[8][2], ukur[8][2];
    for (int i = 0; i < 8; i++) {
        int w, h; tex_size(i, w, h);
        ukur[i][0] = float(w); ukur[i][1] = float(h);
        koord[i][0] = float((bpreg[0x30 + 2 * i] & 0xFFFF) + 1);
        koord[i][1] = float((bpreg[0x31 + 2 * i] & 0xFFFF) + 1);
    }
    const uint32_t ntahap = ((bpreg[0] >> 10) & 15) + 1;
    for (uint32_t s = 0; s < 16; s++)
        for (int k = 0; k < 2; k++) {
            const uint32_t o = s < ntahap ? bpreg[0x28 + s / 2] >> (s & 1 ? 12 : 0) : 0;
            b.skala[s][k] = koord[o >> 3 & 7][k] / ukur[o & 7][k];
            b.skala[s][2 + k] = koord[o >> 3 & 7][k];
        }
    for (int i = 0; i < 4; i++) {
        const uint32_t rf = bpreg[0x27] >> (6 * i), sk = bpreg[0x25 + i / 2] >> (i & 1 ? 8 : 0);
        for (int k = 0; k < 2; k++) b.skalat[i][k] = koord[rf >> 3 & 7][k] / float(1u << (sk >> (4 * k) & 15)) / ukur[rf & 7][k];
    }
    auto s11 = [](uint32_t v) { return int32_t(v << 21) >> 21; };
    for (int i = 0; i < 3; i++) {
        const uint32_t p = bpreg[6 + 3 * i], q = bpreg[7 + 3 * i], r = bpreg[8 + 3 * i];
        const float s = ldexpf(1.0f, int((p >> 22 & 3) | (q >> 22 & 3) << 2 | (r >> 22 & 3) << 4) - 17);
        const float m[8] = {s11(p) * s / 1024, s11(q) * s / 1024, s11(r) * s / 1024, s / 256, s11(p >> 11) * s / 1024, s11(q >> 11) * s / 1024, s11(r >> 11) * s / 1024, 0};
        memcpy(b.indm[2 * i], m, sizeof m);
    }
    b.lain[0] = float(bpreg[0xF3] & 255); b.lain[1] = float((bpreg[0xF3] >> 8) & 255); b.lain[2] = float(bpreg[0x42] & 255) / 255.0f;
    const uint32_t kw = bpreg[0xF2];
    for (int k = 0; k < 3; k++) b.kabutw[k] = float(kw >> (16 - 8 * k) & 255) / 255.0f;
    b.kabutp[0] = float20(bpreg[0xEE]); b.kabutp[1] = float(bpreg[0xEF] & 0xFFFFFF); b.kabutp[2] = float20(bpreg[0xF1]);
    b.kabutp[3] = float(1u << (bpreg[0xF0] & 31));
    return taruh(&b, sizeof b, g_tev_lalu);
}

// ---------------- vertex ----------------
struct Attr { uint32_t mode, at, fmt, n; float scale; const uint8_t *base; uint32_t limit, stride, size; };
struct Plan { uint64_t sidik; uint32_t versi, vfmt, stride, nmtx; uint8_t mtx_ke[9]; Attr pos, nrm, col[2], uv[8]; };
Plan g_plan[8];
uint32_t bagian_byte(uint32_t fmt) { return comp_bytes(fmt); }

void attr_dasar(Attr &x, int array) {
    if (x.mode < 2) return;
    const uint32_t ram = arr_base[array] & 0x1FFFFFFF;
    x.limit = ram < 0x01800000u ? 0x01800000u - ram : ram >= 0x10000000u && ram < 0x14000000u ? 0x14000000u - ram : 0;
    x.base = x.limit ? phys(ram, 1) : nullptr;
    if (!x.base) x.limit = 0;
    x.stride = arr_stride[array];
}
const Plan &plan_vertex(uint32_t f) {
    Plan &pl = g_plan[f];
    if (pl.versi == g_susunan) return pl;
    const uint32_t a = vat_a[f], b = vat_b[f], cg = vat_c[f];
    pl = Plan{};
    pl.versi = g_susunan;
    uint32_t at = 0;
    for (int i = 0; i < 9; i++)
        if ((vcd_lo >> i) & 1) { pl.mtx_ke[pl.nmtx++] = uint8_t(i); at++; }
    const uint32_t pm = (vcd_lo >> 9) & 3, pf = (a >> 1) & 7, pn = (a & 1) ? 3 : 2;
    pl.pos = {pm, at, pf, pn, pf < 4 ? 1.0f / float(1u << ((a >> 4) & 31)) : 1.0f};
    pl.pos.size = comp_bytes(pf) * pn;
    at += attr(pm, pl.pos.size);
    const uint32_t nm = (vcd_lo >> 11) & 3, nbt = (a >> 9) & 1, nf = (a >> 10) & 7;
    pl.nrm = {nm, at, nf, 3, nf == 1 ? 1 / 64.0f : nf == 3 ? 1 / 16384.0f : 1.0f};
    pl.nrm.size = comp_bytes(nf) * 3;
    if (nm == 1) at += comp_bytes(nf) * (nbt ? 9 : 3);
    else if (nm) at += (nm == 2 ? 1 : 2) * ((nbt && (a >> 31)) ? 3 : 1);
    for (int i = 0; i < 2; i++) {
        const uint32_t m = (vcd_lo >> (13 + 2 * i)) & 3, cf = (a >> (14 + 4 * i)) & 7;
        pl.col[i] = {m, at, cf, 1, 0};
        pl.col[i].size = color_bytes(cf);
        at += attr(m, color_bytes(cf));
    }
    const uint32_t cnt[8] = {(a >> 21) & 1, b & 1, (b >> 9) & 1, (b >> 18) & 1, (b >> 27) & 1, (cg >> 5) & 1, (cg >> 14) & 1, (cg >> 23) & 1};
    const uint32_t fmt[8] = {(a >> 22) & 7, (b >> 1) & 7, (b >> 10) & 7, (b >> 19) & 7, (b >> 28) & 7, (cg >> 6) & 7, (cg >> 15) & 7, (cg >> 24) & 7};
    const uint32_t frac[8] = {(a >> 25) & 31, (b >> 4) & 31, (b >> 13) & 31, (b >> 22) & 31, cg & 31, (cg >> 9) & 31, (cg >> 18) & 31, (cg >> 27) & 31};
    uint32_t nuv = 0;
    for (uint32_t i = 0; i < 8; i++) {
        const uint32_t m = (vcd_hi >> (2 * i)) & 3, n = cnt[i] ? 2 : 1, size = comp_bytes(fmt[i]) * n;
        pl.uv[i] = {m, at, fmt[i], n, fmt[i] < 4 ? 1.0f / float(1u << frac[i]) : 1.0f};
        pl.uv[i].size = size;
        at += attr(m, size);
        if (m) nuv = i + 1;
        attr_dasar(pl.uv[i], 4 + int(i));
    }
    attr_dasar(pl.pos, 0);
    attr_dasar(pl.nrm, 1);
    attr_dasar(pl.col[0], 2);
    attr_dasar(pl.col[1], 3);
    // sidik susunan: format, larik sumber, dan langkahnya
    uint64_t s = 0xCBF29CE484222325ull;
    auto campur = [&](uint64_t v) { s = (s ^ v) * 0x9E3779B97F4A7C15ull; s ^= s >> 32; };
    campur(uint64_t(a) << 32 | b); campur(uint64_t(cg) << 32 | vcd_lo); campur(vcd_hi);
    auto larik = [&](const Attr &x) { if (x.mode > 1) { campur(uint64_t(uintptr_t(x.base))); campur(uint64_t(x.stride) << 32 | x.limit); } };
    larik(pl.pos); larik(pl.nrm); larik(pl.col[0]); larik(pl.col[1]);
    for (const Attr &x : pl.uv) larik(x);
    pl.sidik = s;
    pl.vfmt = (nm ? 1 : 0) | (pl.col[0].mode ? 2 : 0) | (pl.col[1].mode ? 4 : 0) | (pl.nmtx ? 8 : 0) | nuv << 4;
    pl.stride = 12 + (nm ? 12 : 0) + (pl.col[0].mode ? 4 : 0) + (pl.col[1].mode ? 4 : 0) + (pl.nmtx ? 12 : 0) + nuv * 8;
    return pl;
}
uint32_t color_value(const uint8_t *p, uint32_t fmt) {
    switch (fmt) {
    case 0: return c565(be16(p));
    case 1: case 2: return rgba(p[0], p[1], p[2], 255);
    case 3: { const uint32_t v = be16(p); return rgba((v >> 12) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17); }
    case 4: { const uint32_t v = (p[0] << 16) | (p[1] << 8) | p[2];
              auto c6 = [](uint32_t x) { return (x << 2) | (x >> 4); };
              return rgba(c6(v >> 18), c6((v >> 12) & 63), c6((v >> 6) & 63), c6(v & 63)); }
    default: return rgba(p[0], p[1], p[2], p[3]);
    }
}
// satu atribut untuk semua vertex: pilihan mode dan format di luar putaran
template <class F> void tiap(const uint8_t *src, uint32_t count, uint32_t vsize, const Attr &a, uint8_t *out, uint32_t stride, F f) {
    static const uint8_t nol[36] = {};
    src += a.at;
    if (a.mode == 1) { for (uint32_t i = 0; i < count; i++, src += vsize, out += stride) f(src, out); return; }
    for (uint32_t i = 0; i < count; i++, src += vsize, out += stride) {
        const uint32_t off = (a.mode == 3 ? be16(src) : *src) * a.stride;
        f(off + a.size <= a.limit ? a.base + off : nol, out);
    }
}
template <int N> void angka(const uint8_t *src, uint32_t count, uint32_t vsize, const Attr &a, uint8_t *out, uint32_t stride) {
    const float s = a.scale;
    const uint32_t n = std::min<uint32_t>(a.n, N);
    auto isi = [&](auto baca) {
        tiap(src, count, vsize, a, out, stride, [&](const uint8_t *p, uint8_t *o) {
            float v[N] = {};
            for (uint32_t k = 0; k < n; k++) v[k] = baca(p, k);
            memcpy(o, v, sizeof v);
        });
    };
    switch (a.fmt) {
    case 0: isi([s](const uint8_t *p, uint32_t k) { return p[k] * s; }); break;
    case 1: isi([s](const uint8_t *p, uint32_t k) { return int8_t(p[k]) * s; }); break;
    case 2: isi([s](const uint8_t *p, uint32_t k) { return be16(p + 2 * k) * s; }); break;
    case 3: isi([s](const uint8_t *p, uint32_t k) { return int16_t(be16(p + 2 * k)) * s; }); break;
    default: isi([](const uint8_t *p, uint32_t k) { const uint32_t v = be32(p + 4 * k); float f; memcpy(&f, &v, 4); return f; }); break;
    }
}
void tulis_vertex_ke(const Plan &pl, const uint8_t *src, uint32_t count, uint32_t vsize, uint8_t *out) {
    if (pl.pos.mode) angka<3>(src, count, vsize, pl.pos, out, pl.stride);
    else for (uint32_t i = 0; i < count; i++) memset(out + i * pl.stride, 0, 12);
    out += 12;
    if (pl.vfmt & 1) { angka<3>(src, count, vsize, pl.nrm, out, pl.stride); out += 12; }
    for (const Attr &c : pl.col) {
        if (!c.mode) continue;
        tiap(src, count, vsize, c, out, pl.stride, [&](const uint8_t *p, uint8_t *o) { const uint32_t v = color_value(p, c.fmt); memcpy(o, &v, 4); });
        out += 4;
    }
    if (pl.nmtx) {
        uint8_t m[12] = {};
        const uint32_t A = xf[0x1018], B = xf[0x1019];
        for (int i = 0; i < 5; i++) m[i] = (A >> (6 * i)) & 63;
        for (int i = 0; i < 4; i++) m[5 + i] = (B >> (6 * i)) & 63;
        for (uint32_t i = 0; i < count; i++) {
            for (uint32_t k = 0; k < pl.nmtx; k++) m[pl.mtx_ke[k]] = src[i * vsize + k] & 63;
            memcpy(out + i * pl.stride, m, 12);
        }
        out += 12;
    }
    for (uint32_t i = 0; i < (pl.vfmt >> 4); i++, out += 8) {
        if (pl.uv[i].mode) angka<2>(src, count, vsize, pl.uv[i], out, pl.stride);
        else for (uint32_t k = 0; k < count; k++) memset(out + k * pl.stride, 0, 8);
    }
}

void tulis_vertex(const Plan &pl, const uint8_t *src, uint32_t count, uint32_t vsize) {
    const size_t awal = g_build.vertex.size();
    g_build.vertex.resize(awal + size_t(count) * pl.stride);
    tulis_vertex_ke(pl, src, count, vsize, g_build.vertex.data() + awal);
}

// ---------------- keadaan gambar ----------------
uint32_t &spek_f(GxPipe &p, int nomor) { return p.spek[GX_SPEK_VERT + nomor - 32]; }

void susun_pipa(GxPipe &p, uint32_t vfmt, uint32_t stride) {
    memset(&p, 0, sizeof p);
    const uint32_t gm = bpreg[0], nkanal = std::min(xf[0x1009] & 3, 2u), ntex = std::min(xf[0x103F] & 15, 8u);
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t v = xf[0x100E + i] & 0x7FFF;
        if ((i & 1) < nkanal) p.spek[i] = v & 2 ? v : v & 1;
    }
    p.spek[4] = nkanal;
    p.spek[5] = ntex;
    const bool dual = xf[0x1012] & 1;
    for (uint32_t i = 0; i < ntex; i++) {
        p.spek[6 + i] = xf[0x1040 + i] & 0xFF6;
        if (dual) p.spek[14 + i] = xf[0x1050 + i] & 0x13F;
    }
    p.spek[22] = dual;
    p.spek[23] = vfmt;
    const uint32_t ntahap = ((gm >> 10) & 15) + 1, nind = std::min((gm >> 16) & 7, 4u);
    spek_f(p, 32) = ntahap;
    for (uint32_t s = 0; s < ntahap; s++) {
        spek_f(p, 33 + s) = bpreg[0xC0 + 2 * s];
        spek_f(p, 49 + s) = bpreg[0xC1 + 2 * s];
        spek_f(p, 65 + s) = (bpreg[0x28 + s / 2] >> (s & 1 ? 12 : 0)) & 0x3FF;
        spek_f(p, 81 + s) = (bpreg[0xF6 + s / 2] >> (s & 1 ? 14 : 4)) & 0x3FF;
        if (nind) spek_f(p, 99 + s) = bpreg[0x10 + s] & 0x1FFFFF;
    }
    for (int i = 0; i < 4; i++) spek_f(p, 97) |= ((bpreg[0xF6 + 2 * i] & 15) | (bpreg[0xF7 + 2 * i] & 15) << 4) << (8 * i);
    spek_f(p, 98) = (bpreg[0xF3] >> 16) & 255;
    spek_f(p, 115) = nind;
    if (nind) spek_f(p, 116) = bpreg[0x27];
    if (const uint32_t fs = bpreg[0xF1] >> 21 & 7) spek_f(p, 118) = fs | (bpreg[0xF1] >> 20 & 1) << 3;
    p.vfmt = vfmt;
    p.stride = stride;
    const uint32_t cm = bpreg[0x41];
    const bool alfa_efb = (bpreg[0x43] & 7) == 1;      // hanya format RGBA6 yang menyimpan alfa
    bool tulis = cm >> 3 & 1;
    if (cm >> 11 & 1) p.campur = 1 | 1 << 7;
    else if (cm & 1) p.campur = 1 | (cm >> 8 & 7) << 1 | (cm >> 5 & 7) << 4;
    else if ((cm & 2) && (cm >> 12 & 15) == 5) tulis = false;   // operasi logika "biarkan"
    p.campur |= uint32_t(tulis) << 8 | uint32_t(alfa_efb && (cm >> 4 & 1)) << 9;
    const uint32_t zm = bpreg[0x40];
    if (zm & 1) p.dalam = zm & 31;
}
uint32_t nomor_pipa(const GxPipe &p) {
    for (size_t i = g_build.pipa.size(); i-- > 0;)
        if (g_build.pipa[i] == p) return uint32_t(i);
    g_build.pipa.push_back(p);
    return uint32_t(g_build.pipa.size() - 1);
}
void susun_ikatan(GxPerintah &d, const GxPipe &p) {
    uint32_t pakai = 0;
    const uint32_t ntahap = p.spek[GX_SPEK_VERT], nind = p.spek[GX_SPEK_VERT + 115 - 32], iref = p.spek[GX_SPEK_VERT + 116 - 32];
    for (uint32_t s = 0; s < ntahap; s++) {
        const uint32_t o = p.spek[GX_SPEK_VERT + 65 - 32 + s];
        if (o & 64) pakai |= 1u << (o & 7);
    }
    for (uint32_t i = 0; i < nind; i++) pakai |= 1u << ((iref >> (6 * i)) & 7);
    for (uint32_t m = 0; m < 8; m++) {
        GxBind &b = d.ikat[m];
        b.tex.reset();
        b.salinan = 0;
        b.sampler = 0;
        if (!(pakai >> m & 1)) continue;
        b.sampler = sampler_bits(m);
        const uint32_t addr = (tex_reg(0x94, m) & 0xFFFFFF) << 5;
        if (const Salinan *s = from_efb_copy(addr)) { b.salinan = s->kunci; b.sampler &= 0x3F; }
        else b.tex = texture(m);
    }
}
void susun_gunting(int16_t *g) {
    const int ox = int(bpreg[0x59] & 0x3FF) * 2, oy = int((bpreg[0x59] >> 10) & 0x3FF) * 2;
    const int x0 = std::max(0, int(bpreg[0x20] >> 12 & 0x7FF) - ox), y0 = std::max(0, int(bpreg[0x20] & 0x7FF) - oy);
    const int x1 = std::min(GX_WIDTH, int(bpreg[0x21] >> 12 & 0x7FF) - ox + 1), y1 = std::min(GX_HEIGHT, int(bpreg[0x21] & 0x7FF) - oy + 1);
    g[0] = int16_t(x0); g[1] = int16_t(y0);
    g[2] = int16_t(std::max(0, x1 - x0)); g[3] = int16_t(std::max(0, y1 - y0));
}

GxPerintah g_kini;                 // perintah yang sedang diisi; masih bisa disambung bila keadaannya sama
bool g_sambung;
uint32_t g_xf_at, g_tev_at, g_nvertex;
void putus() { g_sambung = false; }
bool sama_keadaan(const GxPerintah &a, const GxPerintah &b) {
    if (a.pipa != b.pipa || a.xf != b.xf || a.tev != b.tev || memcmp(a.gunting, b.gunting, sizeof a.gunting)) return false;
    for (int m = 0; m < 8; m++)
        if (a.ikat[m].tex != b.ikat[m].tex || a.ikat[m].salinan != b.ikat[m].salinan || a.ikat[m].sampler != b.ikat[m].sampler) return false;
    return true;
}

uint32_t bentuk_prim(uint32_t prim) { return prim >= 7 ? 2 : prim >= 5 ? 1 : 0; }

// Pastikan perintah terakhir cocok dengan keadaan sekarang dan masih muat `count` vertex; bila tidak, mulai yang baru.
void siap_gambar(uint32_t bentuk, uint32_t count, const Plan &pl) {
    static uint32_t bentuk_lalu, vfmt_lalu, stride_lalu;
    const bool muat = g_sambung && g_nvertex + count <= 65535 && pl.vfmt == vfmt_lalu && pl.stride == stride_lalu;
    if (muat && !ubah_xf && !ubah_bp && bentuk == bentuk_lalu) return;
    static GxPipe p;
    static GxPerintah lama;
    if (muat) lama = g_kini;
    const bool baru = g_build.perintah.empty() || !g_sambung;
    if (baru || ubah_xf) g_xf_at = blok_xf();
    if (baru || ubah_bp) g_tev_at = blok_tev();
    susun_pipa(p, pl.vfmt, pl.stride);
    p.bentuk = bentuk | (bentuk == 0 ? (bpreg[0] >> 14 & 3) << 4 : 0);
    g_kini.jenis = GX_GAMBAR;
    susun_ikatan(g_kini, p);
    susun_gunting(g_kini.gunting);
    if ((bpreg[0x42] >> 8 & 1) && (p.campur >> 9 & 1)) {
        // alfa yang disimpan konstanta; bila campurannya memakai alfa asli, alfa itu dikirim lewat keluaran kedua
        const uint32_t s = p.campur >> 1 & 7, t = p.campur >> 4 & 7;
        const bool asli = (p.campur & 1) && !(p.campur >> 7 & 1) && ((s & 6) == 4 || (t & 6) == 4);
        spek_f(p, 117) = asli ? 2 : 1;
        if (asli) p.campur |= 1u << 10;
    }
    g_kini.pipa = nomor_pipa(p);
    g_kini.xf = g_xf_at;
    g_kini.tev = g_tev_at;
    ubah_xf = ubah_bp = false;
    bentuk_lalu = bentuk; vfmt_lalu = pl.vfmt; stride_lalu = pl.stride;
    if (muat && sama_keadaan(g_kini, lama)) return;    // register berubah tetapi hasilnya sama: tetap disambung
    g_kini.vertex = uint32_t(g_build.vertex.size());
    g_kini.indeks = uint32_t(g_build.indeks.size());
    g_kini.jumlah = 0;
    g_build.perintah.push_back(g_kini);
    g_nvertex = 0;
    g_sambung = true;
}
// indeks satu primitif ke daftar segitiga/garis/titik; peta (boleh kosong) = nomor vertex sesudah yang kembar disatukan
uint32_t jumlah_indeks(uint32_t prim, uint32_t count) {
    switch (prim) {
    case 0: case 1: return count / 4 * 6 + (count % 4 == 3 ? 3 : 0);
    case 2: return count / 3 * 3;
    case 3: case 4: return count < 3 ? 0 : (count - 2) * 3;
    case 5: return count / 2 * 2;
    case 6: return count < 2 ? 0 : (count - 1) * 2;
    default: return count;
    }
}
template <class P> void tulis_indeks(uint16_t *o, uint32_t prim, uint32_t count, P peta) {
    auto tiga = [&](uint32_t a, uint32_t b, uint32_t c) { o[0] = peta(a); o[1] = peta(b); o[2] = peta(c); o += 3; };
    switch (prim) {
    case 0: case 1:
        for (uint32_t i = 0; i + 3 < count; i += 4) { tiga(i, i + 1, i + 2); tiga(i, i + 2, i + 3); }
        if (count % 4 == 3) tiga(count - 3, count - 2, count - 1);
        break;
    case 2: for (uint32_t i = 0; i + 2 < count; i += 3) tiga(i, i + 1, i + 2); break;
    case 3: for (uint32_t i = 0; i + 2 < count; i++) i & 1 ? tiga(i + 1, i, i + 2) : tiga(i, i + 1, i + 2); break;
    case 4: for (uint32_t i = 1; i + 1 < count; i++) tiga(0, i, i + 1); break;
    case 5: for (uint32_t i = 0; i + 1 < count; i += 2) { *o++ = peta(i); *o++ = peta(i + 1); } break;
    case 6: for (uint32_t i = 0; i + 1 < count; i++) { *o++ = peta(i); *o++ = peta(i + 1); } break;
    default: for (uint32_t i = 0; i < count; i++) *o++ = peta(i); break;
    }
}

void draw(uint8_t op, const uint8_t *data, uint32_t count, uint32_t vsize) {
    const uint32_t prim = (op >> 3) & 7, bentuk = bentuk_prim(prim);
    if (!count || (bentuk == 0 && ((bpreg[0] >> 14 & 3) == 3 || count < 3))) return;
    if (op == 0x98 && count == 8) {    // __GXSendFlushPrim: delapan vertex nol untuk membilas pipa GPU, tidak menggambar apa pun
        uint32_t i = 0;
        while (i < count * vsize && !data[i]) i++;
        if (i == count * vsize) return;
    }
    const Plan &pl = plan_vertex(op & 7);
    siap_gambar(bentuk, count, pl);
    const uint32_t dasar = g_nvertex, n = jumlah_indeks(prim, count);
    tulis_vertex(pl, data, count, vsize);
    g_nvertex += count;
    const size_t awal = g_build.indeks.size();
    g_build.indeks.resize(awal + n);
    tulis_indeks(g_build.indeks.data() + awal, prim, count, [dasar](uint32_t i) { return uint16_t(dasar + i); });
    g_build.perintah.back().jumlah += n;
}

// ---------------- model yang tidak berubah ----------------
// Primitif berurutan di dalam display list diurai sekali, vertex kembarnya disatukan, lalu dipakai ulang selama isi
// display list dan larik sumbernya sama. Isi diperiksa per blok 512 byte; hasil periksa berlaku sampai game
// menyatakan data vertex berubah (perintah 0x48) atau frame selesai.
struct Rentang { const uint8_t *p; uint32_t len; uint64_t sidik; };
struct Simpanan {
    uint32_t len = 0, nvertex = 0, dipakai = 0, tunda = 0, meleset = 0;
    uint64_t draws = 0, asal = 0;
    std::vector<Rentang> rentang;
    std::vector<uint8_t> vertex;
    std::vector<uint16_t> indeks;
};
std::unordered_map<uint64_t, Simpanan> g_simpanan;
size_t g_simpanan_byte;
uint32_t g_masa = 1;               // naik saat hasil periksa blok harus diulang

uint64_t sidik_blok(const uint8_t *p) {
    static struct { const uint8_t *p; uint32_t masa; uint64_t v; } memo[8192];
    auto &m = memo[(uintptr_t(p) >> 9) * 0x9E3779B1u >> 7 & 8191];
    if (m.p == p && m.masa == g_masa) return m.v;
    m.p = p; m.masa = g_masa;
    return m.v = hash_bytes(0xCBF29CE484222325ull, p, 512);
}
uint64_t sidik_rentang(const uint8_t *p, uint32_t len) {   // blok rata 512; RAM game selalu kelipatan 512
    const uint8_t *a = reinterpret_cast<const uint8_t *>(uintptr_t(p) & ~uintptr_t(511)), *z = p + len;
    uint64_t h = 0;
    for (; a < z; a += 512) { h = (h ^ sidik_blok(a)) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; }
    return h;
}
bool urai_simpanan(Simpanan &s, const uint8_t *p, size_t len, uint32_t f, const Plan &pl, uint32_t vsize) {
    static std::vector<uint8_t> unik;
    static std::vector<int32_t> meja;
    static std::vector<uint16_t> peta;
    size_t at = 0, akhir = 0, total = 0;
    s.draws = s.asal = 0;
    while (at < len) {
        if (!p[at]) { at++; continue; }
        if (p[at] < 0x80 || p[at] >= 0xA8 || (p[at] & 7u) != f || at + 3 > len) break;
        const uint32_t count = be16(p + at + 1);
        if (at + 3 + size_t(count) * vsize > len) break;
        at += 3 + size_t(count) * vsize;
        akhir = at;
        total += count;
        s.draws++;
    }
    s.len = uint32_t(akhir);
    s.asal = total;
    if (total < 24 || total > 200000 || !vsize) return false;
    size_t besar = 64;
    while (besar < total * 2) besar *= 2;
    meja.assign(besar, -1);
    unik.clear();
    s.indeks.clear();
    uint32_t n = 0;
    for (at = 0; at < akhir;) {
        if (!p[at]) { at++; continue; }
        const uint32_t prim = p[at] >> 3 & 7, count = be16(p + at + 1);
        const uint8_t *v = p + at + 3;
        peta.resize(count);
        for (uint32_t i = 0; i < count; i++, v += vsize) {
            uint64_t h = hash_bytes(0x9E3779B97F4A7C15ull, v, vsize);
            size_t k = (h ^ h >> 32) & (besar - 1);
            while (meja[k] >= 0 && memcmp(unik.data() + size_t(meja[k]) * vsize, v, vsize)) k = (k + 1) & (besar - 1);
            if (meja[k] < 0) { if (n >= 65535) return false; meja[k] = int32_t(n++); unik.insert(unik.end(), v, v + vsize); }
            peta[i] = uint16_t(meja[k]);
        }
        const size_t awal = s.indeks.size();
        s.indeks.resize(awal + jumlah_indeks(prim, count));
        tulis_indeks(s.indeks.data() + awal, prim, count, [&](uint32_t i) { return peta[i]; });
        at += 3 + size_t(count) * vsize;
    }
    // rentang larik yang dibaca
    s.rentang.clear();
    s.rentang.push_back({p, s.len, 0});
    bool sah = true;
    auto larik = [&](const Attr &x) {
        if (x.mode < 2) return;
        uint32_t lo = ~0u, hi = 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *q = unik.data() + size_t(i) * vsize + x.at;
            const uint32_t k = x.mode == 3 ? be16(q) : *q;
            lo = std::min(lo, k); hi = std::max(hi, k);
        }
        if (uint64_t(hi) * x.stride + x.size > x.limit) { sah = false; return; }
        s.rentang.push_back({x.base + size_t(lo) * x.stride, (hi - lo) * x.stride + x.size, 0});
    };
    larik(pl.pos); larik(pl.nrm); larik(pl.col[0]); larik(pl.col[1]);
    for (const Attr &x : pl.uv) larik(x);
    if (!sah) return false;
    for (Rentang &x : s.rentang) x.sidik = sidik_rentang(x.p, x.len);
    s.nvertex = n;
    s.vertex.resize(size_t(n) * pl.stride);
    tulis_vertex_ke(pl, unik.data(), n, vsize, s.vertex.data());
    return true;
}
// Gambar deretan primitif di `p`; hasil = byte yang sudah dikerjakan, 0 = kerjakan lewat jalur biasa.
size_t deret(const uint8_t *p, size_t len) {
    const uint32_t f = p[0] & 7;
    if (p[0] >= 0xA8 || (bpreg[0] >> 14 & 3) == 3) return 0;
    const Plan &pl = plan_vertex(f);
    uint64_t kunci = (uint64_t(uintptr_t(p)) * 0x9E3779B97F4A7C15ull) ^ pl.sidik ^ uint64_t(len) << 40;
    if (pl.nmtx) kunci ^= (uint64_t(xf[0x1019]) << 32 | xf[0x1018]) * 0xD6E8FEB86659FD93ull;
    Simpanan &s = g_simpanan[kunci];
    s.dipakai = frame_no;
    if (s.tunda > frame_no) return 0;
    bool ada = s.nvertex != 0;
    for (size_t i = 0; ada && i < s.rentang.size(); i++) ada = sidik_rentang(s.rentang[i].p, s.rentang[i].len) == s.rentang[i].sidik;
    if (!ada) {
        // yang isinya berubah terus (dianimasikan CPU) tidak disimpan dulu
        if (s.nvertex && ++s.meleset >= 3) { s.tunda = frame_no + 120; s.meleset = 0; s.nvertex = 0; return 0; }
        g_simpanan_byte -= s.vertex.capacity();
        const bool jadi = urai_simpanan(s, p, len, f, pl, vertex_size_cepat(f));
        g_simpanan_byte += s.vertex.capacity();
        if (!jadi) { s.nvertex = 0; s.tunda = frame_no + 600; return 0; }
    } else if (s.meleset && frame_no % 64 == 0) s.meleset = 0;
    st.draws += s.draws;
    st.vertices += s.asal;
    siap_gambar(0, s.nvertex, pl);
    const uint32_t dasar = g_nvertex;
    const size_t av = g_build.vertex.size(), ai = g_build.indeks.size(), n = s.indeks.size();
    g_build.vertex.resize(av + s.vertex.size());
    memcpy(g_build.vertex.data() + av, s.vertex.data(), s.vertex.size());
    g_build.indeks.resize(ai + n);
    uint16_t *o = g_build.indeks.data() + ai;
    const uint16_t *q = s.indeks.data();
    for (size_t i = 0; i < n; i++) o[i] = uint16_t(q[i] + dasar);
    g_nvertex += s.nvertex;
    g_build.perintah.back().jumlah += uint32_t(n);
    return s.len;
}
void simpanan_rapikan() {
    if (frame_no % 64 && g_simpanan_byte < (48u << 20)) return;
    const uint32_t batas = g_simpanan_byte < (48u << 20) ? 300 : 2;
    for (auto it = g_simpanan.begin(); it != g_simpanan.end();) {
        if (frame_no - it->second.dipakai > batas) { g_simpanan_byte -= it->second.vertex.capacity(); it = g_simpanan.erase(it); }
        else ++it;
    }
}

// ---------------- salinan EFB dan akhir frame ----------------
void daerah(int16_t *a) {
    a[0] = int16_t(bpreg[0x49] & 0x3FF); a[1] = int16_t(bpreg[0x49] >> 10 & 0x3FF);
    a[2] = int16_t((bpreg[0x4A] & 0x3FF) + 1); a[3] = int16_t((bpreg[0x4A] >> 10 & 0x3FF) + 1);
}
void terbitkan() {
    pthread_mutex_lock(&front_lock);
    // semua frame ditampilkan: salinan EFB frame ini bisa dipakai frame berikutnya
    const uint64_t t0 = host_us();
    while (g_has_ready) pthread_cond_wait(&front_cond, &front_lock);
    g_tunggu_layar += host_us() - t0;
    std::swap(g_ready, g_build);
    g_has_ready = true;
    pthread_mutex_unlock(&front_lock);
    g_build.bersih();
    g_xf_lalu = g_tev_lalu = {};
    putus();
    frame_no++;
    g_masa++;
    tex_rapikan();
    simpanan_rapikan();
    ubah_xf = ubah_bp = true;
}
void salin_efb(uint32_t data) {
    putus();
    GxPerintah d{};
    daerah(d.asal);
    const bool xfb = data >> 14 & 1;
    if (xfb) d.jenis = GX_TAMPIL;
    else {
        const uint32_t f = (data >> 3) & 15, addr = (bpreg[0x4B] & 0xFFFFFF) << 5, format = (f >> 1) | (f & 1) << 3;
        const bool separuh = data >> 9 & 1;
        d.jenis = GX_SALIN;
        d.kunci = (addr >> 5) + 1;
        d.format = format | (data >> 15 & 1) << 4 | uint32_t((bpreg[0x43] & 7) == 3) << 5;
        d.w = int16_t(d.asal[2] >> separuh);
        d.h = int16_t(d.asal[3] >> separuh);
        if (d.w < 1) d.w = 1;
        if (d.h < 1) d.h = 1;
        tandai_salinan(addr);
        efb_copies[addr] = {d.kunci, efb_stamp(addr), d.w, d.h};
        ubah_bp = true;            // tekstur yang sedang terpasang bisa berubah arti
        static std::map<uint64_t, bool> sudah;
        if (sudah.size() < 100 && sudah.emplace(uint64_t(addr) << 32 | uint32_t(d.w) << 16 | uint32_t(d.h) << 6 | d.format, true).second) host_log("[gx] salinan EFB %d,%d %dx%d -> 0x%08X %dx%d format %u", d.asal[0], d.asal[1], d.asal[2], d.asal[3], addr, d.w, d.h, d.format);
    }
    g_build.perintah.push_back(d);
    if (data >> 11 & 1) {          // hapus sesudah menyalin
        const uint32_t cm = bpreg[0x41], ar = bpreg[0x4F], gb = bpreg[0x50];
        const bool alfa_efb = (bpreg[0x43] & 7) == 1;
        d.jenis = GX_HAPUS;
        d.bagian = (cm >> 3 & 1) | (cm >> 4 & 1) << 1 | (bpreg[0x40] >> 4 & 1) << 2;
        if (!alfa_efb) d.bagian |= (d.bagian & 1) << 1;
        d.warna = rgba(ar & 255, gb >> 8 & 255, gb & 255, alfa_efb ? ar >> 8 & 255 : 255);
        d.kedalaman = float(bpreg[0x51] & 0xFFFFFF) / 16777215.0f;
        if (d.bagian) g_build.perintah.push_back(d);
    }
    if (xfb) terbitkan();
}
void draw_reset() {
    memset(xf, 0, sizeof xf); memset(tevraw, 0, sizeof tevraw); memset(tlut, 0, sizeof tlut);
    memset(arr_base, 0, sizeof arr_base); memset(arr_stride, 0, sizeof arr_stride); memset(g_plan, 0, sizeof g_plan);
    textures.clear(); efb_copies.clear(); g_build.bersih();
    g_xf_lalu = g_tev_lalu = {};
    putus();
}
