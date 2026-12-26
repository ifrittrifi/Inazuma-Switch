#version 450
// Unit transformasi GX (XF): matriks posisi/normal, pencahayaan, dan penyusunan koordinat tekstur.
// Susunan register XF masuk lewat konstanta spesialisasi, isinya lewat UBO.
layout(constant_id = 0) const uint C0 = 0;      // kontrol kanal: warna 0, warna 1, alfa 0, alfa 1
layout(constant_id = 1) const uint C1 = 0;
layout(constant_id = 2) const uint A0 = 0;
layout(constant_id = 3) const uint A1 = 0;
layout(constant_id = 4) const uint NKANAL = 0;
layout(constant_id = 5) const uint NTEX = 0;
layout(constant_id = 6) const uint T0 = 0;
layout(constant_id = 7) const uint T1 = 0;
layout(constant_id = 8) const uint T2 = 0;
layout(constant_id = 9) const uint T3 = 0;
layout(constant_id = 10) const uint T4 = 0;
layout(constant_id = 11) const uint T5 = 0;
layout(constant_id = 12) const uint T6 = 0;
layout(constant_id = 13) const uint T7 = 0;
layout(constant_id = 14) const uint P0 = 0;
layout(constant_id = 15) const uint P1 = 0;
layout(constant_id = 16) const uint P2 = 0;
layout(constant_id = 17) const uint P3 = 0;
layout(constant_id = 18) const uint P4 = 0;
layout(constant_id = 19) const uint P5 = 0;
layout(constant_id = 20) const uint P6 = 0;
layout(constant_id = 21) const uint P7 = 0;
layout(constant_id = 22) const uint DUAL = 0;
layout(constant_id = 23) const uint VFMT = 0;   // bit 0 normal, 1 warna 0, 2 warna 1, 3 indeks matriks, 4-7 jumlah uv

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNrm;
layout(location = 2) in vec4 aCol0;
layout(location = 3) in vec4 aCol1;
layout(location = 4) in uvec4 aMtxA;    // posisi/normal, tex 0-2
layout(location = 5) in uvec4 aMtxB;    // tex 3-6
layout(location = 6) in uvec4 aMtxC;    // tex 7
layout(location = 7) in vec2 aUv0;
layout(location = 8) in vec2 aUv1;
layout(location = 9) in vec2 aUv2;
layout(location = 10) in vec2 aUv3;
layout(location = 11) in vec2 aUv4;
layout(location = 12) in vec2 aUv5;
layout(location = 13) in vec2 aUv6;
layout(location = 14) in vec2 aUv7;

struct Lampu { ivec4 warna; vec4 cosatt; vec4 distatt; vec4 pos; vec4 dir; };
layout(set = 0, binding = 0, std140) uniform Xf {
    vec4 pos[64];
    vec4 nrm[32];
    vec4 post[64];
    Lampu lampu[8];
    ivec4 amb[2], mat[2];
    vec4 proj, projz;       // projz = (p4, p5, orto, 0)
    vec4 vp, vpz;           // (sx, sy, ox, oy), (sz, oz, lebar EFB, tinggi EFB)
    uvec4 mtx;              // register indeks matriks A dan B
};

layout(location = 0) out vec4 oCol0;
layout(location = 1) out vec4 oCol1;
layout(location = 2) out vec3 oTex[8];

bool ada(uint bit) { return (VFMT & bit) != 0u; }

ivec4 cahaya(uint ctl, vec3 p, vec3 n, ivec4 amb_, ivec4 mat_) {
    if ((ctl & 2u) == 0u) return mat_;
    ivec4 acc = amb_;
    const uint topeng = ((ctl >> 2) & 15u) | ((ctl >> 7) & 0xF0u), dif = (ctl >> 7) & 3u, att = (ctl >> 9) & 3u;
    for (int i = 0; i < 8; i++) {
        if ((topeng & (1u << i)) == 0u) continue;
        vec3 l = lampu[i].pos.xyz - p;
        float a = 1.0;
        if (att == 1u) {                 // spekular
            l = length(l) > 0.0 ? normalize(l) : n;
            a = dot(n, l) >= 0.0 ? max(0.0, dot(n, lampu[i].dir.xyz)) : 0.0;
            const vec3 k = vec3(1.0, a, a * a);
            const vec3 d = dif == 0u ? lampu[i].distatt.xyz : normalize(lampu[i].distatt.xyz);
            a = max(0.0, dot(lampu[i].cosatt.xyz, k)) / dot(d, k);
        } else if (att == 3u) {          // sorot
            const float d2 = dot(l, l), d = sqrt(d2);
            l = d > 0.0 ? l / d : n;
            const float c = max(0.0, dot(l, lampu[i].dir.xyz));
            a = max(0.0, dot(lampu[i].cosatt.xyz, vec3(1.0, c, c * c))) / dot(lampu[i].distatt.xyz, vec3(1.0, d, d2));
        } else l = length(l) > 0.0 ? normalize(l) : n;
        if (dif == 1u) a *= dot(l, n);
        else if (dif >= 2u) a *= max(0.0, dot(l, n));
        acc += ivec4(round(clamp(a * vec4(lampu[i].warna), -1e6, 1e6)));
    }
    acc = clamp(acc, 0, 255);
    acc += acc >> 7;
    return (mat_ * acc) >> 8;
}

vec3 texgen(uint reg, uint post_, vec2 uv, vec3 n, uint m, ivec4 c0, ivec4 c1) {
    const uint jenis = (reg >> 4) & 7u, baris = (reg >> 7) & 31u;
    if (jenis == 2u) return vec3(vec2(c0.rg) / 255.0, 1.0);
    if (jenis == 3u) return vec3(vec2(c1.rg) / 255.0, 1.0);
    vec4 s = vec4(uv, 1.0, 1.0);
    if (baris == 0u) s = vec4(aPos, 1.0);
    else if (baris == 1u) s = vec4(ada(1u) ? aNrm : vec3(0), 1.0);
    if ((reg & 4u) == 0u) s.z = 1.0;     // bentuk masukan AB11
    vec3 t = vec3(dot(pos[m & 63u], s), dot(pos[(m + 1u) & 63u], s), 1.0);
    if ((reg & 2u) != 0u) t.z = dot(pos[(m + 2u) & 63u], s);
    if (DUAL != 0u) {
        if ((post_ & 256u) != 0u && length(t) > 0.0) t = normalize(t);
        const uint q = post_ & 63u;
        const vec4 v = vec4(t, 1.0);
        t = vec3(dot(post[q], v), dot(post[(q + 1u) & 63u], v), dot(post[(q + 2u) & 63u], v));
    }
    return t;
}

void main() {
    const bool per = ada(8u);
    const uint pm = (per ? aMtxA.x : mtx.x) & 63u, nm = pm & 31u;
    const vec4 s = vec4(aPos, 1.0);
    const vec3 e = vec3(dot(pos[pm], s), dot(pos[(pm + 1u) & 63u], s), dot(pos[(pm + 2u) & 63u], s));
    vec3 n = vec3(0);
    if (ada(1u)) {
        n = vec3(dot(nrm[nm].xyz, aNrm), dot(nrm[(nm + 1u) & 31u].xyz, aNrm), dot(nrm[(nm + 2u) & 31u].xyz, aNrm));
        if (length(n) > 0.0) n = normalize(n);
    }
    const ivec4 v0 = ada(2u) ? ivec4(round(aCol0 * 255.0)) : ivec4(255);
    const ivec4 v1 = ada(4u) ? ivec4(round(aCol1 * 255.0)) : v0;
    ivec4 c0 = v0, c1 = v1;
    if (NKANAL > 0u) {
        c0.rgb = cahaya(C0, e, n, (C0 & 64u) != 0u ? v0 : amb[0], (C0 & 1u) != 0u ? v0 : mat[0]).rgb;
        c0.a = cahaya(A0, e, n, (A0 & 64u) != 0u ? v0 : amb[0], (A0 & 1u) != 0u ? v0 : mat[0]).a;
        c1 = c0;
    }
    if (NKANAL > 1u) {
        c1.rgb = cahaya(C1, e, n, (C1 & 64u) != 0u ? v1 : amb[1], (C1 & 1u) != 0u ? v1 : mat[1]).rgb;
        c1.a = cahaya(A1, e, n, (A1 & 64u) != 0u ? v1 : amb[1], (A1 & 1u) != 0u ? v1 : mat[1]).a;
    }
    oCol0 = vec4(c0) / 255.0;
    oCol1 = vec4(c1) / 255.0;
    const vec2 uv[8] = vec2[8](aUv0, aUv1, aUv2, aUv3, aUv4, aUv5, aUv6, aUv7);
#define BARIS(r) (((r) >> 7) & 31u)
#define UV(r) (BARIS(r) >= 5u ? uv[(BARIS(r) - 5u) & 7u] : vec2(0))
#define TEX(i, r, p, vm, um) oTex[i] = NTEX > uint(i) ? texgen(r, p, UV(r), n, per ? vm : ((um) & 63u), c0, c1) : vec3(0, 0, 1)
    TEX(0, T0, P0, aMtxA.y, mtx.x >> 6);
    TEX(1, T1, P1, aMtxA.z, mtx.x >> 12);
    TEX(2, T2, P2, aMtxA.w, mtx.x >> 18);
    TEX(3, T3, P3, aMtxB.x, mtx.x >> 24);
    TEX(4, T4, P4, aMtxB.y, mtx.y);
    TEX(5, T5, P5, aMtxB.z, mtx.y >> 6);
    TEX(6, T6, P6, aMtxB.w, mtx.y >> 12);
    TEX(7, T7, P7, aMtxC.x, mtx.y >> 18);

    const bool orto = projz.z != 0.0;
    const float cx = proj.x * e.x + (orto ? proj.y : proj.y * e.z);
    const float cy = proj.z * e.y + (orto ? proj.w : proj.w * e.z);
    const float cz = projz.x * e.z + projz.y;
    const float w = orto ? 1.0 : -e.z;
    // viewport GX menghasilkan piksel EFB; dikembalikan ke ruang klip agar GPU yang membagi dengan w
    gl_Position = vec4(((cx * vp.x + w * vp.z) / vpz.z * 2.0) - w, ((cy * vp.y + w * vp.w) / vpz.w * 2.0) - w, cz * vpz.x + w * vpz.y, w);
}
