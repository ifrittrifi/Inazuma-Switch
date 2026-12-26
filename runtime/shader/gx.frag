#version 450
// TEV GX: sampai 16 tahap, bilangan bulat seperti perangkat aslinya. Register tahap masuk lewat konstanta
// spesialisasi, sehingga driver membuang tahap yang tidak dipakai.
layout(constant_id = 32) const uint NTAHAP = 1;
#define K(n, i) layout(constant_id = i) const uint n = 0;
K(CE0,33) K(CE1,34) K(CE2,35) K(CE3,36) K(CE4,37) K(CE5,38) K(CE6,39) K(CE7,40) K(CE8,41) K(CE9,42) K(CE10,43) K(CE11,44) K(CE12,45) K(CE13,46) K(CE14,47) K(CE15,48)
K(AE0,49) K(AE1,50) K(AE2,51) K(AE3,52) K(AE4,53) K(AE5,54) K(AE6,55) K(AE7,56) K(AE8,57) K(AE9,58) K(AE10,59) K(AE11,60) K(AE12,61) K(AE13,62) K(AE14,63) K(AE15,64)
K(OR0,65) K(OR1,66) K(OR2,67) K(OR3,68) K(OR4,69) K(OR5,70) K(OR6,71) K(OR7,72) K(OR8,73) K(OR9,74) K(OR10,75) K(OR11,76) K(OR12,77) K(OR13,78) K(OR14,79) K(OR15,80)
K(KS0,81) K(KS1,82) K(KS2,83) K(KS3,84) K(KS4,85) K(KS5,86) K(KS6,87) K(KS7,88) K(KS8,89) K(KS9,90) K(KS10,91) K(KS11,92) K(KS12,93) K(KS13,94) K(KS14,95) K(KS15,96)
K(SWAP,97)      // empat tabel tukar kanal, 8 bit per tabel
K(ALFA,98)      // bit 0-2 op 0, 3-5 op 1, 6-7 gabungan
K(IN0,99) K(IN1,100) K(IN2,101) K(IN3,102) K(IN4,103) K(IN5,104) K(IN6,105) K(IN7,106) K(IN8,107) K(IN9,108) K(IN10,109) K(IN11,110) K(IN12,111) K(IN13,112) K(IN14,113) K(IN15,114)
K(NIND,115)
K(IREF,116)
K(DSTA,117)     // 1 = alfa keluaran diganti konstanta
K(KABUT,118)    // 0 = tanpa kabut, selain itu fungsi kabut GX; bit 3 = proyeksi ortografik

layout(location = 0) in vec4 iCol0;
layout(location = 1) in vec4 iCol1;
layout(location = 2) in vec3 iTex[8];
layout(location = 0) out vec4 hasil;

layout(set = 0, binding = 1, std140) uniform Tev {
    ivec4 reg0[4];      // PREV, C0-C2
    ivec4 konst[4];
    vec4 ukuran[8];     // (skala s, skala t, lebar, tinggi) per koordinat/tekstur
    ivec4 indm[6];      // per matriks: (ma, mc, me, skala), (mb, md, mf, 0)
    ivec4 lain;         // ref alfa 0, ref alfa 1, alfa tujuan, skala koordinat tak langsung
    vec4 kabutw;        // warna kabut (0-255)
    vec4 kabutp;        // a, b, c, skala kedalaman
};
layout(set = 1, binding = 0) uniform sampler2D t0;
layout(set = 1, binding = 1) uniform sampler2D t1;
layout(set = 1, binding = 2) uniform sampler2D t2;
layout(set = 1, binding = 3) uniform sampler2D t3;
layout(set = 1, binding = 4) uniform sampler2D t4;
layout(set = 1, binding = 5) uniform sampler2D t5;
layout(set = 1, binding = 6) uniform sampler2D t6;
layout(set = 1, binding = 7) uniform sampler2D t7;

ivec4 R[4];
ivec4 ind[4];
vec2 geser;

vec2 koord(uint i) {
    const vec3 t = iTex[i];
    return t.z == 0.0 ? clamp(t.xy * 0.5, -1.0, 1.0) : t.xy / t.z;
}
ivec4 sampel(uint m, vec2 uv) {
    vec4 c;
    switch (m) {
    case 0u: c = texture(t0, uv); break;
    case 1u: c = texture(t1, uv); break;
    case 2u: c = texture(t2, uv); break;
    case 3u: c = texture(t3, uv); break;
    case 4u: c = texture(t4, uv); break;
    case 5u: c = texture(t5, uv); break;
    case 6u: c = texture(t6, uv); break;
    default: c = texture(t7, uv); break;
    }
    return ivec4(round(c * 255.0));
}
ivec4 tukar(ivec4 c, uint tabel) {
    const uint s = (SWAP >> (tabel * 8u)) & 255u;
    return ivec4(c[s & 3u], c[(s >> 2) & 3u], c[(s >> 4) & 3u], c[(s >> 6) & 3u]);
}
int pecahan(uint k) { return k == 0u ? 255 : k == 1u ? 223 : k == 2u ? 191 : k == 3u ? 159 : k == 4u ? 128 : k == 5u ? 96 : k == 6u ? 64 : 32; }
ivec3 konst_rgb(uint k) {
    if (k < 8u) return ivec3(pecahan(k));
    if (k < 12u) return ivec3(0);
    if (k < 16u) return konst[k - 12u].rgb;
    return ivec3(konst[k & 3u][(k - 16u) >> 2]);
}
int konst_a(uint k) {
    if (k < 8u) return pecahan(k);
    if (k < 16u) return 0;
    return konst[k & 3u][(k - 16u) >> 2];
}
ivec3 masuk_rgb(uint k, ivec4 tex, ivec4 ras, ivec3 kon) {
    switch (k) {
    case 0u: return R[0].rgb;
    case 1u: return R[0].aaa;
    case 2u: return R[1].rgb;
    case 3u: return R[1].aaa;
    case 4u: return R[2].rgb;
    case 5u: return R[2].aaa;
    case 6u: return R[3].rgb;
    case 7u: return R[3].aaa;
    case 8u: return tex.rgb;
    case 9u: return tex.aaa;
    case 10u: return ras.rgb;
    case 11u: return ras.aaa;
    case 12u: return ivec3(255);
    case 13u: return ivec3(128);
    case 14u: return kon;
    default: return ivec3(0);
    }
}
int masuk_a(uint k, ivec4 tex, ivec4 ras, int kon) {
    switch (k) {
    case 0u: return R[0].a;
    case 1u: return R[1].a;
    case 2u: return R[2].a;
    case 3u: return R[3].a;
    case 4u: return tex.a;
    case 5u: return ras.a;
    case 6u: return kon;
    default: return 0;
    }
}
int bias(uint b) { return b == 1u ? 128 : b == 2u ? -128 : 0; }
ivec3 campur3(ivec3 a, ivec3 b, ivec3 c, ivec3 d, uint e) {
    const uint sk = (e >> 20) & 3u;
    const bool kurang = ((e >> 18) & 1u) != 0u;
    const int kiri = sk == 1u ? 1 : sk == 2u ? 2 : 0, kanan = sk == 3u ? 1 : 0;
    ivec3 l = ((a << 8) + (b - a) * (c + (c >> 7))) << kiri;
    l = (l + (sk == 3u ? 0 : kurang ? 127 : 128)) >> 8;
    const ivec3 dd = (d + bias((e >> 16) & 3u)) << kiri;
    return (kurang ? dd - l : dd + l) >> kanan;
}
int campur1(int a, int b, int c, int d, uint e) {
    const uint sk = (e >> 20) & 3u;
    const bool kurang = ((e >> 18) & 1u) != 0u;
    const int kiri = sk == 1u ? 1 : sk == 2u ? 2 : 0, kanan = sk == 3u ? 1 : 0;
    int l = ((a << 8) + (b - a) * (c + (c >> 7))) << kiri;
    l = (l + (sk == 3u ? 0 : kurang ? 127 : 128)) >> 8;
    const int dd = (d + bias((e >> 16) & 3u)) << kiri;
    return (kurang ? dd - l : dd + l) >> kanan;
}
bool banding(uint mode, bool sama, ivec4 a, ivec4 b) {
    const int x = mode == 0u ? a.r : mode == 1u ? a.r | (a.g << 8) : a.r | (a.g << 8) | (a.b << 16);
    const int y = mode == 0u ? b.r : mode == 1u ? b.r | (b.g << 8) : b.r | (b.g << 8) | (b.b << 16);
    return sama ? x == y : x > y;
}

void tahap(uint ce, uint ae, uint ord, uint ks, uint icmd) {
    // tekstur, dengan geseran dari tahap tak langsung
    const uint kt = (ord >> 3) & 7u, pt = ord & 7u;
    vec2 uv = koord(kt) * ukuran[kt].xy;             // dalam texel
    if (NIND > 0u && (icmd & 0x1FFFFFu) != 0u) {
        ivec3 c = ind[icmd & 3u].abg;
        const uint f = (icmd >> 2) & 3u, bs = (icmd >> 4) & 7u, mid = (icmd >> 9) & 15u;
        const uint sw = (icmd >> 13) & 7u, tw = (icmd >> 16) & 7u;
        c = f == 0u ? c : f == 1u ? c >> 3 : f == 2u ? c >> 4 : c >> 5;
        const int bn = f == 0u ? -128 : 1;
        if ((bs & 1u) != 0u) c.x += bn;
        if ((bs & 2u) != 0u) c.y += bn;
        if ((bs & 4u) != 0u) c.z += bn;
        vec2 g = vec2(0);
        const uint mi = mid & 3u, mt = mid >> 2;
        if (mi != 0u) {
            const uint q = (mi - 1u) * 2u;
            const float s = exp2(float(indm[q].w) - 17.0);
            if (mt == 0u) g = vec2(dot(vec3(indm[q].xyz), vec3(c)), dot(vec3(indm[q + 1u].xyz), vec3(c))) * s / 1024.0;
            else g = uv * float(mt == 1u ? c.x : c.y) * s / 256.0;
            if (mt == 0u) g *= 128.0 / 128.0;
        }
        const float ls[8] = float[8](0.0, 256.0, 128.0, 64.0, 32.0, 16.0, 0.0, 0.0);
        if (sw >= 6u) uv.x = 0.0; else if (sw > 0u) uv.x = mod(uv.x, ls[sw]);
        if (tw >= 6u) uv.y = 0.0; else if (tw > 0u) uv.y = mod(uv.y, ls[tw]);
        geser = ((icmd >> 20) & 1u) != 0u ? geser + g : g;
        uv += geser;
    } else geser = vec2(0);
    ivec4 tex = ivec4(255);
    if ((ord & 64u) != 0u) tex = sampel(pt, uv / ukuran[pt].zw);
    tex = tukar(tex, (ae >> 2) & 3u);
    const uint kr = (ord >> 7) & 7u;
    ivec4 ras = kr == 0u ? ivec4(round(iCol0 * 255.0)) : kr == 1u ? ivec4(round(iCol1 * 255.0)) : ivec4(0);
    ras = tukar(ras, ae & 3u);
    const ivec3 kc = konst_rgb(ks & 31u);
    const int ka = konst_a((ks >> 5) & 31u);

    // masukan a, b, c dipotong 8 bit, d bertanda 11 bit
    const ivec3 ca = masuk_rgb((ce >> 12) & 15u, tex, ras, kc) & 255, cb = masuk_rgb((ce >> 8) & 15u, tex, ras, kc) & 255;
    const ivec3 cc = masuk_rgb((ce >> 4) & 15u, tex, ras, kc) & 255, cd = masuk_rgb(ce & 15u, tex, ras, kc);
    const int aa = masuk_a((ae >> 13) & 7u, tex, ras, ka) & 255, ab = masuk_a((ae >> 10) & 7u, tex, ras, ka) & 255;
    const int ac = masuk_a((ae >> 7) & 7u, tex, ras, ka) & 255, ad = masuk_a((ae >> 4) & 7u, tex, ras, ka);
    ivec3 oc;
    int oa;
    if (((ce >> 16) & 3u) != 3u) oc = campur3(ca, cb, cc, cd, ce);
    else {
        const uint m = (ce >> 20) & 3u;
        const bool sama = ((ce >> 18) & 1u) != 0u;
        if (m == 3u) oc = cd + ivec3((sama ? ca.r == cb.r : ca.r > cb.r) ? cc.r : 0, (sama ? ca.g == cb.g : ca.g > cb.g) ? cc.g : 0,
                                     (sama ? ca.b == cb.b : ca.b > cb.b) ? cc.b : 0);
        else oc = cd + (banding(m, sama, ivec4(ca, 0), ivec4(cb, 0)) ? cc : ivec3(0));
    }
    if (((ae >> 16) & 3u) != 3u) oa = campur1(aa, ab, ac, ad, ae);
    else {
        const uint m = (ae >> 20) & 3u;
        const bool sama = ((ae >> 18) & 1u) != 0u;
        const bool ya = m == 3u ? (sama ? aa == ab : aa > ab) : banding(m, sama, ivec4(ca, 0), ivec4(cb, 0));
        oa = ad + (ya ? ac : 0);
    }
    oc = ((ce >> 19) & 1u) != 0u ? clamp(oc, 0, 255) : clamp(oc, -1024, 1023);
    oa = ((ae >> 19) & 1u) != 0u ? clamp(oa, 0, 255) : clamp(oa, -1024, 1023);
    R[(ce >> 22) & 3u].rgb = oc;
    R[(ae >> 22) & 3u].a = oa;
}
bool lolos(uint op, int a, int r) {
    switch (op) {
    case 0u: return false;
    case 1u: return a < r;
    case 2u: return a == r;
    case 3u: return a <= r;
    case 4u: return a > r;
    case 5u: return a != r;
    case 6u: return a >= r;
    default: return true;
    }
}

void main() {
    R[0] = reg0[0]; R[1] = reg0[1]; R[2] = reg0[2]; R[3] = reg0[3];
    geser = vec2(0);
#define TAKLANGSUNG(i) if (NIND > uint(i)) { const uint rf = (IREF >> (6 * i)) & 63u; const uint kt = rf >> 3, pt = rf & 7u; \
        const int sk = (lain.w >> (8 * i)) & 255; \
        ind[i] = sampel(pt, koord(kt) * ukuran[kt].xy / vec2(1 << (sk & 15), 1 << (sk >> 4)) / ukuran[pt].zw); }
    TAKLANGSUNG(0) TAKLANGSUNG(1) TAKLANGSUNG(2) TAKLANGSUNG(3)
#define TAHAP(i) if (NTAHAP > uint(i)) tahap(CE##i, AE##i, OR##i, KS##i, IN##i);
    TAHAP(0) TAHAP(1) TAHAP(2) TAHAP(3) TAHAP(4) TAHAP(5) TAHAP(6) TAHAP(7)
    TAHAP(8) TAHAP(9) TAHAP(10) TAHAP(11) TAHAP(12) TAHAP(13) TAHAP(14) TAHAP(15)
    ivec4 c = R[0] & 255;
    const uint o0 = ALFA & 7u, o1 = (ALFA >> 3) & 7u, gab = (ALFA >> 6) & 3u;
    const bool l0 = lolos(o0, c.a, lain.x), l1 = lolos(o1, c.a, lain.y);
    if (!(gab == 0u ? l0 && l1 : gab == 1u ? l0 || l1 : gab == 2u ? l0 != l1 : l0 == l1)) discard;
    vec4 w = vec4(c);
    if (KABUT != 0u) {
        const float z = gl_FragCoord.z * 16777215.0;
        float ze = (KABUT & 8u) != 0u ? kabutp.x * gl_FragCoord.z : kabutp.x * 16777216.0 / (kabutp.y - floor(z / kabutp.w));
        float f = clamp(ze - kabutp.z, 0.0, 1.0);
        const uint t = KABUT & 7u;
        if (t == 4u) f = 1.0 - exp2(-8.0 * f);
        else if (t == 5u) f = 1.0 - exp2(-8.0 * f * f);
        else if (t == 6u) f = exp2(-8.0 * (1.0 - f));
        else if (t == 7u) f = exp2(-8.0 * (1.0 - f) * (1.0 - f));
        w.rgb = mix(w.rgb, kabutw.rgb, f);
    }
    if (DSTA != 0u) w.a = float(lain.z);
    hasil = w / 255.0;
}
