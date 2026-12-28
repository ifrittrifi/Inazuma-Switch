// Pembuat SPIR-V untuk unit transformasi (XF) dan TEV GX. Semua hitungan memakai pecahan 0-1: jauh lebih murah di GPU
// Switch daripada bilangan bulat, dan selisihnya di bawah satu tingkat warna. Perbandingan TEV dan uji alfa dibulatkan
// dulu, jadi hasilnya tetap persis.
#include "shader_gx.h"
#include <map>
#include <stddef.h>
#include <string.h>

namespace {
struct V { uint32_t id = 0; int n = 0; };          // nilai pecahan 1-4 komponen; id 0 = nol
enum : uint32_t { Name_ = 5, ExtInst = 12, TypeVoid = 19, TypeBool = 20, TypeInt = 21, TypeFloat = 22, TypeVector = 23, TypeImage = 25,
    TypeSampledImage = 27, TypeArray = 28, TypeStruct = 30, TypePointer = 32, TypeFunction = 33, Constant = 43, ConstantComposite = 44,
    Variable = 59, Load = 61, Store = 62, AccessChain = 65, Decorate = 71, MemberDecorate = 72, Shuffle = 79, Construct = 80, Extract = 81,
    Sample = 87, FNegate = 127, IAdd = 128, FAdd = 129, FSub = 131, FMul = 133, FDiv = 136, Dot = 148, LogicalEqual = 164,
    LogicalNotEqual = 165, LogicalOr = 166, LogicalAnd = 167, LogicalNot = 168, Select = 169, FOrdEqual = 180, FOrdNotEqual = 182, FOrdLess = 184,
    FOrdGreater = 186, FOrdLessEqual = 188, FOrdGreaterEqual = 190, ShiftRight = 194, BitAnd = 199 };
enum : uint32_t { Floor = 8, Exp2 = 29, Sqrt = 31, InvSqrt = 32, FMax = 40, FClamp = 43, NClamp = 81 };
enum : uint32_t { UniformConstant = 0, Input = 1, Uniform = 2, Output = 3 };

struct Rakit {
    std::vector<uint32_t> hias, tipe, kode, antarmuka;
    std::map<std::vector<uint32_t>, uint32_t> ada;
    uint32_t nomor = 0, ext, tf[5] = {}, tu, tb, tuv4, fungsi;
    uint32_t baru() { return ++nomor; }
    static void op(std::vector<uint32_t> &o, uint32_t kod, std::initializer_list<uint32_t> a) { o.push_back(uint32_t(a.size() + 1) << 16 | kod); o.insert(o.end(), a); }
    // tipe/konstanta: yang sama dipakai bersama. posisi = letak id hasil di antara operand
    uint32_t sekali(uint32_t kod, std::vector<uint32_t> a, size_t posisi) {
        std::vector<uint32_t> kunci = a; kunci.push_back(kod);
        uint32_t &id = ada[kunci];
        if (id) return id;
        id = baru();
        a.insert(a.begin() + posisi, id);
        tipe.push_back(uint32_t(a.size() + 1) << 16 | kod);
        tipe.insert(tipe.end(), a.begin(), a.end());
        return id;
    }
    Rakit() {
        ext = baru();
        fungsi = baru();
        tf[1] = sekali(TypeFloat, {32}, 0);
        for (uint32_t i = 2; i < 5; i++) tf[i] = sekali(TypeVector, {tf[1], i}, 0);
        tu = sekali(TypeInt, {32, 0}, 0);
        tb = sekali(TypeBool, {}, 0);
        tuv4 = sekali(TypeVector, {tu, 4}, 0);
    }
    uint32_t penunjuk(uint32_t kelas, uint32_t t) { return sekali(TypePointer, {kelas, t}, 0); }
    uint32_t u(uint32_t v) { return sekali(Constant, {tu, v}, 1); }
    V k(float f, int n = 1) {
        uint32_t b; memcpy(&b, &f, 4);
        const uint32_t s = sekali(Constant, {tf[1], b}, 1);
        if (n == 1) return {s, 1};
        std::vector<uint32_t> a(n + 1, s); a[0] = tf[n];
        return {sekali(ConstantComposite, a, 1), n};
    }
    uint32_t mentah(uint32_t kod, uint32_t t, std::initializer_list<uint32_t> a) {
        const uint32_t id = baru();
        kode.push_back(uint32_t(a.size() + 3) << 16 | kod); kode.push_back(t); kode.push_back(id);
        kode.insert(kode.end(), a);
        return id;
    }
    V lebar(V a, int n) {          // skalar -> vektor
        if (a.n == n) return a;
        if (n == 1) return ambil(a, {0});
        const uint32_t i = a.id;
        return {n == 2 ? mentah(Construct, tf[2], {i, i}) : n == 3 ? mentah(Construct, tf[3], {i, i, i}) : mentah(Construct, tf[4], {i, i, i, i}), n};
    }
    V dua(uint32_t kod, V a, V b) { const int n = a.n > b.n ? a.n : b.n; a = lebar(a, n); b = lebar(b, n); return {mentah(kod, tf[n], {a.id, b.id}), n}; }
    V tambah(V a, V b) { return !a.id ? b : !b.id ? a : dua(FAdd, a, b); }
    V kurang(V a, V b) { return !b.id ? a : !a.id ? V{mentah(FNegate, tf[b.n], {b.id}), b.n} : dua(FSub, a, b); }
    V kali(V a, V b) { return !a.id || !b.id ? V{} : dua(FMul, a, b); }
    V bagi(V a, V b) { return dua(FDiv, a, b); }
    V dot(V a, V b) { return {mentah(Dot, tf[1], {a.id, b.id}), 1}; }
    V luar(uint32_t f, V a) { return {mentah(ExtInst, tf[a.n], {ext, f, a.id}), a.n}; }
    V maks(V a, V b) { b = lebar(b, a.n); return {mentah(ExtInst, tf[a.n], {ext, FMax, a.id, b.id}), a.n}; }
    V jepit(V a, float lo, float hi, uint32_t f = FClamp) { return {mentah(ExtInst, tf[a.n], {ext, f, a.id, k(lo, a.n).id, k(hi, a.n).id}), a.n}; }
    V ambil(V a, std::initializer_list<uint32_t> c) {
        if (c.size() == 1) return {mentah(Extract, tf[1], {a.id, *c.begin()}), 1};
        const uint32_t id = baru();
        kode.push_back(uint32_t(c.size() + 5) << 16 | Shuffle); kode.insert(kode.end(), {tf[c.size()], id, a.id, a.id});
        kode.insert(kode.end(), c);
        return {id, int(c.size())};
    }
    V rangkai(V a, V b) { return {mentah(Construct, tf[a.n + b.n], {a.id, b.id}), a.n + b.n}; }
    V rangkai(V a, V b, V c) { return {mentah(Construct, tf[a.n + b.n + c.n], {a.id, b.id, c.id}), a.n + b.n + c.n}; }
    uint32_t banding(uint32_t kod, V a, V b) { return mentah(kod, tb, {a.id, b.id}); }
    V pilih(uint32_t syarat, V a, V b) {
        const int n = a.n > b.n ? a.n : b.n; a = lebar(a, n); b = lebar(b, n);
        uint32_t s = syarat;
        if (n > 1) {
            const uint32_t t = sekali(TypeVector, {tb, uint32_t(n)}, 0);
            s = n == 2 ? mentah(Construct, t, {s, s}) : n == 3 ? mentah(Construct, t, {s, s, s}) : mentah(Construct, t, {s, s, s, s});
        }
        return {mentah(Select, tf[n], {s, a.id, b.id}), n};
    }
    V satuan(V v) { return kali(v, luar(InvSqrt, maks(dot(v, v), k(1e-30f)))); }   // normalize yang aman untuk vektor nol
    uint32_t peubah(uint32_t kelas, uint32_t t) {
        const uint32_t p = penunjuk(kelas, t), id = baru();
        op(tipe, Variable, {p, id, kelas});
        if (kelas == Input || kelas == Output) antarmuka.push_back(id);
        return id;
    }
    uint32_t lokasi(uint32_t kelas, uint32_t t, uint32_t lok) { const uint32_t id = peubah(kelas, t); op(hias, Decorate, {id, 30, lok}); return id; }
    V masukan(int n, uint32_t lok) { const uint32_t id = lokasi(Input, tf[n], lok); return {mentah(Load, tf[n], {id}), n}; }
    // UBO sebagai larik vec4 (nilai uint dibaca lewat larik kedua yang sejajar)
    uint32_t ubo[2] = {}, ubo_ikat = 0, ubo_besar = 0;
    uint32_t larik(bool bulat) {
        uint32_t &id = ubo[bulat];
        if (id) return id;
        const uint32_t t = baru(), s = baru(), n = u(ubo_besar / 16);
        op(tipe, TypeArray, {t, bulat ? tuv4 : tf[4], n});
        op(hias, Decorate, {t, 6, 16});
        op(tipe, TypeStruct, {s, t});
        op(hias, Decorate, {s, 2});
        op(hias, MemberDecorate, {s, 0, 35, 0});
        id = peubah(Uniform, s);
        op(hias, Decorate, {id, 34, 0});
        op(hias, Decorate, {id, 33, ubo_ikat});
        return id;
    }
    V isi(size_t byte, int n = 4) {
        const uint32_t p = mentah(AccessChain, penunjuk(Uniform, tf[4]), {larik(false), u(0), u(uint32_t(byte / 16))});
        const V v{mentah(Load, tf[4], {p}), 4};
        return n == 4 ? v : n == 1 ? ambil(v, {uint32_t(byte / 4 % 4)}) : n == 2 ? ambil(v, {uint32_t(byte / 4 % 4), uint32_t(byte / 4 % 4) + 1}) : ambil(v, {0, 1, 2});
    }
    V isi_ke(size_t byte, uint32_t indeks) {       // larik vec4 mulai `byte`, indeks dari register
        const uint32_t i = byte ? mentah(IAdd, tu, {indeks, u(uint32_t(byte / 16))}) : indeks;
        const uint32_t p = mentah(AccessChain, penunjuk(Uniform, tf[4]), {larik(false), u(0), i});
        return {mentah(Load, tf[4], {p}), 4};
    }
    uint32_t isi_u(size_t byte) {
        const uint32_t p = mentah(AccessChain, penunjuk(Uniform, tuv4), {larik(true), u(0), u(uint32_t(byte / 16))});
        return mentah(Extract, tu, {mentah(Load, tuv4, {p}), uint32_t(byte / 4 % 4)});
    }
    std::vector<uint32_t> selesai(bool vertex) {
        std::vector<uint32_t> o{0x07230203, 0x00010300, 0, nomor + 3, 0};
        const uint32_t tv = nomor + 1, tfn = nomor + 2;
        op(o, 17, {1});                                              // Capability Shader
        o.insert(o.end(), {6u << 16 | 11, ext, 0x4C534C47, 0x6474732E, 0x3035342E, 0});   // "GLSL.std.450"
        op(o, 14, {0, 1});                                           // MemoryModel Logical GLSL450
        o.push_back(uint32_t(5 + antarmuka.size()) << 16 | 15);        // EntryPoint "main"
        o.insert(o.end(), {vertex ? 0u : 4u, fungsi, 0x6E69616D, 0});
        o.insert(o.end(), antarmuka.begin(), antarmuka.end());
        if (!vertex) op(o, 16, {fungsi, 7});                         // OriginUpperLeft
        o.insert(o.end(), hias.begin(), hias.end());
        o.insert(o.end(), tipe.begin(), tipe.end());
        op(o, TypeVoid, {tv});
        op(o, TypeFunction, {tfn, tv});
        op(o, 54, {tv, fungsi, 0, tfn});
        op(o, 248, {nomor + 3});
        o[3] = nomor + 4;
        o.insert(o.end(), kode.begin(), kode.end());
        op(o, 253, {});
        op(o, 56, {});
        return o;
    }
};
#define XF(x) offsetof(BlokXf, x)
#define TV(x) offsetof(BlokTev, x)

// koordinat tekstur yang benar-benar dibaca fragment, dan apakah perlu dibagi z
uint32_t koordinat_dipakai(const GxPipe &p) {
    const uint32_t *f = p.spek + GX_SPEK_VERT - 32;
    uint32_t pakai = 0;
    for (uint32_t s = 0; s < f[32]; s++) if ((f[65 + s] & 64) || (f[115] && (f[99 + s] & 0x1FFFFF))) pakai |= 1u << (f[65 + s] >> 3 & 7);
    for (uint32_t i = 0; i < f[115]; i++) pakai |= 1u << (f[116] >> (6 * i + 3) & 7);
    return pakai & ((1u << p.spek[5]) - 1);
}
bool dibagi(const GxPipe &p, uint32_t i) {
    const uint32_t jenis = p.spek[6 + i] >> 4 & 7;
    return jenis != 2 && jenis != 3 && ((p.spek[6 + i] & 2) || p.spek[22]);
}
uint32_t warna_dipakai(const GxPipe &p) {
    const uint32_t *f = p.spek + GX_SPEK_VERT - 32;
    uint32_t pakai = 0;
    for (uint32_t s = 0; s < f[32]; s++) if ((f[65 + s] >> 7 & 7) < 2) pakai |= 1u << (f[65 + s] >> 7 & 7);
    return pakai;
}
}  // namespace

std::vector<uint32_t> shader_vertex(const GxPipe &p) {
    Rakit r;
    r.ubo_ikat = 0;
    r.ubo_besar = sizeof(BlokXf);
    const uint32_t *k = p.spek;
    const uint32_t vf = p.vfmt, nkanal = k[4], ntex = k[5];
    // atribut: nomor lokasi sama dengan urutan di gpu.cpp
    const V pos = r.masukan(3, 0);
    V nrm, w0, w1, uv[8];
    uint32_t mt[3] = {};
    if (vf & 1) nrm = r.masukan(3, 1);
    if (vf & 2) w0 = r.masukan(4, 2);
    if (vf & 4) w1 = r.masukan(4, 3);
    if (vf & 8) for (uint32_t i = 0; i < 3; i++) mt[i] = r.mentah(Load, r.tuv4, {r.lokasi(Input, r.tuv4, 4 + i)});
    for (uint32_t i = 0; i < (vf >> 4) && i < 8; i++) uv[i] = r.masukan(2, 7 + i);
    if (!w0.id) w0 = r.k(1, 4);
    if (!w1.id) w1 = w0;

    // indeks matriks: 0 = posisi/normal, 1-8 = koordinat tekstur
    auto matriks = [&](uint32_t i) {
        if (vf & 8) return r.mentah(Extract, r.tu, {mt[i / 4], i % 4});
        const uint32_t g = i < 5 ? r.isi_u(XF(mtx)) : r.isi_u(XF(mtx) + 4), geser = i < 5 ? 6 * i : 6 * (i - 5);
        return r.mentah(BitAnd, r.tu, {geser ? r.mentah(ShiftRight, r.tu, {g, r.u(geser)}) : g, r.u(63)});
    };
    auto maju = [&](uint32_t i, uint32_t n, uint32_t topeng) { return n ? r.mentah(BitAnd, r.tu, {r.mentah(IAdd, r.tu, {i, r.u(n)}), r.u(topeng)}) : i; };
    auto kali3 = [&](size_t awal, uint32_t m, V s, int baris) {
        V o = r.rangkai(r.dot(r.isi_ke(awal, m), s), r.dot(r.isi_ke(awal, maju(m, 1, 63)), s));
        return baris == 3 ? r.rangkai(o, r.dot(r.isi_ke(awal, maju(m, 2, 63)), s)) : o;
    };
    const uint32_t pm = matriks(0);
    const V s4 = r.rangkai(pos, r.k(1)), e = kali3(XF(pos), pm, s4, 3);
    V n;
    if (vf & 1) {
        const uint32_t nm = r.mentah(BitAnd, r.tu, {pm, r.u(31)});
        V b[3];
        for (uint32_t i = 0; i < 3; i++) b[i] = r.dot(r.ambil(r.isi_ke(XF(nrm), maju(nm, i, 31)), {0, 1, 2}), nrm);
        n = r.satuan(r.rangkai(b[0], b[1], b[2]));
    }
    auto cahaya = [&](uint32_t ctl, V verteks, int ke) {
        const V bahan = ctl & 1 ? verteks : r.isi(XF(mat) + 16 * ke);
        if (!(ctl & 2)) return bahan;
        V acc = ctl & 64 ? verteks : r.isi(XF(amb) + 16 * ke);
        const uint32_t topeng = (ctl >> 2 & 15) | (ctl >> 7 & 0xF0), dif = n.id ? ctl >> 7 & 3 : 0, att = ctl >> 9 & 3;
        const bool nol = !n.id && (ctl >> 7 & 3);              // tanpa normal, cahaya baur selalu nol
        for (uint32_t i = 0; i < 8 && !nol; i++) {
            if (!(topeng >> i & 1)) continue;
            const size_t L = XF(lampu) + i * sizeof(BlokXf::lampu[0]);
            V a, l;
            if (att == 1 || att == 3 || dif) l = r.kurang(r.isi(L + 48, 3), e);
            if (att == 1) {                                 // spekular
                l = r.satuan(l);
                if (!n.id) continue;
                const V x = r.pilih(r.banding(FOrdGreaterEqual, r.dot(n, l), r.k(0)), r.maks(r.dot(n, r.isi(L + 64, 3)), r.k(0)), r.k(0));
                const V q = r.rangkai(r.k(1), x, r.kali(x, x));
                const V d = ctl >> 7 & 3 ? r.satuan(r.isi(L + 32, 3)) : r.isi(L + 32, 3);
                a = r.bagi(r.maks(r.dot(r.isi(L + 16, 3), q), r.k(0)), r.dot(d, q));
            } else if (att == 3) {                          // sorot
                const V d2 = r.dot(l, l), kebalikan = r.luar(InvSqrt, r.maks(d2, r.k(1e-30f)));
                l = r.kali(l, kebalikan);
                const V c = r.maks(r.dot(l, r.isi(L + 64, 3)), r.k(0));
                a = r.bagi(r.maks(r.dot(r.isi(L + 16, 3), r.rangkai(r.k(1), c, r.kali(c, c))), r.k(0)),
                           r.dot(r.isi(L + 32, 3), r.rangkai(r.k(1), r.kali(d2, kebalikan), d2)));
            } else if (dif) l = r.satuan(l);
            if (dif) {
                V c = r.dot(l, n);
                if (dif >= 2) c = r.maks(c, r.k(0));
                a = a.id ? r.kali(a, c) : c;
            }
            const V sinar = r.isi(L);
            acc = r.tambah(acc, a.id ? r.jepit(r.kali(sinar, a), -4000, 4000, NClamp) : sinar);
        }
        return r.kali(bahan, r.jepit(acc, 0, 1));
    };
    V c0 = w0, c1 = w1;
    auto kanal = [&](uint32_t cw, uint32_t ca, V v, int ke) {
        const V a = cahaya(cw, v, ke);
        return cw == ca ? a : r.rangkai(r.ambil(a, {0, 1, 2}), r.ambil(cahaya(ca, v, ke), {3}));
    };
    if (nkanal > 0) c1 = c0 = kanal(k[0], k[2], w0, 0);
    if (nkanal > 1) c1 = kanal(k[1], k[3], w1, 1);

    auto keluar = [&](V v, uint32_t lok) { Rakit::op(r.kode, Store, {r.lokasi(Output, r.tf[v.n], lok), v.id}); };
    const uint32_t wp = warna_dipakai(p), kp = koordinat_dipakai(p);
    if (wp & 1) keluar(c0, 0);
    if (wp & 2) keluar(c1, 1);
    for (uint32_t i = 0; i < ntex; i++) {
        if (!(kp >> i & 1)) continue;
        const uint32_t reg = k[6 + i], jenis = reg >> 4 & 7, baris = reg >> 7 & 31;
        if (jenis == 2 || jenis == 3) { keluar(r.ambil(jenis == 2 ? c0 : c1, {0, 1}), 2 + i); continue; }
        V s;
        if (baris == 0) s = pos;
        else if (baris == 1) s = nrm.id ? nrm : r.k(0, 3);
        else {
            const V t = baris >= 5 ? uv[(baris - 5) & 7] : V{};
            s = r.rangkai(t.id ? t : r.k(0, 2), r.k(1));
        }
        if (!(reg & 4) && baris < 2) s = r.rangkai(r.ambil(s, {0, 1}), r.k(1));     // bentuk masukan AB11
        s = r.rangkai(s, r.k(1));
        V t = kali3(XF(pos), matriks(1 + i), s, reg & 2 ? 3 : 2);
        if (k[22]) {
            if (t.n == 2) t = r.rangkai(t, r.k(1));
            const uint32_t post = k[14 + i], q = post & 63;
            if (post & 256) t = r.satuan(t);
            const V v = r.rangkai(t, r.k(1));
            t = r.rangkai(r.dot(r.isi(XF(post) + 16 * q), v), r.dot(r.isi(XF(post) + 16 * ((q + 1) & 63)), v), r.dot(r.isi(XF(post) + 16 * ((q + 2) & 63)), v));
        }
        keluar(t, 2 + i);
    }

    const V pr = r.isi(XF(proj)), pz = r.isi(XF(projz)), vp = r.isi(XF(vp)), vz = r.isi(XF(vpz));
    const V ex = r.ambil(e, {0}), ey = r.ambil(e, {1}), ez = r.ambil(e, {2}), satu = r.k(1);
    const uint32_t orto = r.banding(FOrdNotEqual, r.ambil(pz, {2}), r.k(0));
    const V zatau1 = r.pilih(orto, satu, ez), w = r.pilih(orto, satu, r.kurang(V{}, ez));
    const V cx = r.tambah(r.kali(r.ambil(pr, {0}), ex), r.kali(r.ambil(pr, {1}), zatau1));
    const V cy = r.tambah(r.kali(r.ambil(pr, {2}), ey), r.kali(r.ambil(pr, {3}), zatau1));
    const V cz = r.tambah(r.kali(r.ambil(pz, {0}), ez), r.ambil(pz, {1}));
    // viewport GX menghasilkan piksel EFB; dikembalikan ke ruang klip agar GPU yang membagi dengan w
    auto layar = [&](V c, uint32_t i) {
        const V a = r.tambah(r.kali(c, r.ambil(vp, {i})), r.kali(w, r.ambil(vp, {2 + i})));
        return r.kurang(r.kali(r.bagi(a, r.ambil(vz, {2 + i})), r.k(2)), w);
    };
    const V z = r.tambah(r.kali(cz, r.ambil(vz, {0})), r.kali(w, r.ambil(vz, {1})));
    const uint32_t gp = r.peubah(Output, r.tf[4]);
    Rakit::op(r.hias, Decorate, {gp, 11, 0});                         // BuiltIn Position
    Rakit::op(r.kode, Store, {gp, r.rangkai(r.rangkai(layar(cx, 0), layar(cy, 1)), z, w).id});
    if ((p.bentuk & 3) == 2) {
        const uint32_t ps = r.peubah(Output, r.tf[1]);
        Rakit::op(r.hias, Decorate, {ps, 11, 1});                     // BuiltIn PointSize
        Rakit::op(r.kode, Store, {ps, satu.id});
    }
    return r.selesai(true);
}

std::vector<uint32_t> shader_fragment(const GxPipe &p) {
    Rakit r;
    r.ubo_ikat = 1;
    r.ubo_besar = sizeof(BlokTev);
    const uint32_t *f = p.spek + GX_SPEK_VERT - 32;     // nomor register sama dengan susun_pipa
    const uint32_t ntahap = f[32], swap = f[97], nind = f[115];
    const uint32_t kp = koordinat_dipakai(p), wp = warna_dipakai(p);
    V warna[2], koord[8];
    for (uint32_t i = 0; i < 2; i++) if (wp >> i & 1) warna[i] = r.masukan(4, i);
    for (uint32_t i = 0; i < 8; i++) {
        if (!(kp >> i & 1)) continue;
        if (!dibagi(p, i)) { koord[i] = r.masukan(2, 2 + i); continue; }
        const V t = r.masukan(3, 2 + i), z = r.ambil(t, {2}), xy = r.ambil(t, {0, 1});
        koord[i] = r.pilih(r.banding(FOrdEqual, z, r.k(0)), r.jepit(r.kali(xy, r.k(0.5f)), -1, 1), r.bagi(xy, z));
    }
    uint32_t gambar[8] = {}, tgambar = 0;
    auto sampel = [&](uint32_t m, V uv) {
        if (!tgambar) tgambar = r.sekali(TypeSampledImage, {r.sekali(TypeImage, {r.tf[1], 1, 0, 0, 0, 1, 0}, 0)}, 0);
        if (!gambar[m]) {
            gambar[m] = r.peubah(UniformConstant, tgambar);
            Rakit::op(r.hias, Decorate, {gambar[m], 34, 1});
            Rakit::op(r.hias, Decorate, {gambar[m], 33, m});
        }
        return V{r.mentah(Sample, r.tf[4], {r.mentah(Load, tgambar, {gambar[m]}), uv.id}), 4};
    };
    auto bulat = [&](V v) { return r.luar(Floor, r.tambah(r.kali(v, r.k(255)), r.k(0.5f))); };          // 0-1 -> 0-255 bulat
    auto potong8 = [&](V v) {      // & 255 untuk nilai di luar 0-1
        const V b = bulat(v);
        return r.kali(r.kurang(b, r.kali(r.luar(Floor, r.kali(b, r.k(1 / 256.f))), r.k(256))), r.k(1 / 255.f));
    };
    auto tukar = [&](V c, uint32_t tabel) {
        const uint32_t s = swap >> (tabel * 8) & 255;
        return s == 0xE4 ? c : r.ambil(c, {s & 3, s >> 2 & 3, s >> 4 & 3, s >> 6 & 3});
    };
    V ind[4], geser;
    for (uint32_t i = 0; i < nind && i < 4; i++) {
        const uint32_t rf = f[116] >> (6 * i) & 63, kt = rf >> 3;
        ind[i] = bulat(sampel(rf & 7, koord[kt].id ? r.kali(koord[kt], r.isi(TV(skalat) + 16 * i, 2)) : r.k(0, 2)));
    }

    // register TEV: warna dan alfa terpisah; `aman` = pasti 0-1. Nilai awal diambil dari UBO saat dibutuhkan.
    struct Reg { V v; bool aman = false; } C[4], A[4];
    auto reg_c = [&](uint32_t i, bool delapan) {
        if (!C[i].v.id) return r.isi((delapan ? TV(reg8) : TV(reg0)) + 16 * i, 3);
        return delapan && !C[i].aman ? potong8(C[i].v) : C[i].v;
    };
    auto reg_a = [&](uint32_t i, bool delapan) {
        if (!A[i].v.id) return r.isi((delapan ? TV(reg8) : TV(reg0)) + 16 * i + 12, 1);
        return delapan && !A[i].aman ? potong8(A[i].v) : A[i].v;
    };
    static const float pecahan[8] = {255, 223, 191, 159, 128, 96, 64, 32};
    struct Sudah { uint32_t kunci; V v; };
    std::vector<Sudah> sudah;
    for (uint32_t s = 0; s < ntahap; s++) {
        const uint32_t ce = f[33 + s], ae = f[49 + s], ord = f[65 + s], ks = f[81 + s], icmd = nind ? f[99 + s] & 0x1FFFFF : 0;
        const uint32_t kt = ord >> 3 & 7, pt = ord & 7, kr = ord >> 7 & 7;
        V tex, ras;
        V kuv = koord[kt].id ? koord[kt] : r.k(0, 2);
        if (icmd) {
            V uvt = r.kali(kuv, r.ambil(r.isi(TV(skala) + 16 * s), {2, 3}));       // dalam texel
            const uint32_t fm = icmd >> 2 & 3, bs = icmd >> 4 & 7, mid = icmd >> 9 & 15, sw = icmd >> 13 & 7, tw = icmd >> 16 & 7;
            const V sumber = ind[icmd & 3];
            V g;
            if ((mid & 3) && sumber.id) {
                V c = r.ambil(sumber, {3, 2, 1});
                if (fm) c = r.luar(Floor, r.kali(c, r.k(fm == 1 ? 1 / 8.f : fm == 2 ? 1 / 16.f : 1 / 32.f)));
                const float bn = fm ? 1 : -128;
                if (bs) c = r.tambah(c, r.rangkai(r.k(bs & 1 ? bn : 0), r.k(bs & 2 ? bn : 0), r.k(bs & 4 ? bn : 0)));
                const size_t m = TV(indm) + 32 * ((mid & 3) - 1);
                if (mid >> 2 == 0) g = r.rangkai(r.dot(r.isi(m, 3), c), r.dot(r.isi(m + 16, 3), c));
                else g = r.kali(uvt, r.kali(r.ambil(c, {mid >> 2 == 1 ? 0u : 1u}), r.isi(m + 12, 1)));
            }
            static const float ls[8] = {0, 256, 128, 64, 32, 16, 0, 0};
            auto lipat = [&](uint32_t w, uint32_t ke) {
                const V x = r.ambil(uvt, {ke});
                if (!w) return x;
                if (w >= 6) return r.k(0);
                return r.kurang(x, r.kali(r.luar(Floor, r.kali(x, r.k(1 / ls[w]))), r.k(ls[w])));
            };
            if (sw || tw) uvt = r.rangkai(lipat(sw, 0), lipat(tw, 1));
            geser = icmd >> 20 & 1 ? r.tambah(geser, g) : g;
            uvt = r.tambah(uvt, geser);
            if (ord & 64) {
                const V sk = r.isi(TV(skala) + 16 * s);
                tex = sampel(pt, r.kali(uvt, r.bagi(r.ambil(sk, {0, 1}), r.ambil(sk, {2, 3}))));
            }
        } else {
            geser = V{};
            if (ord & 64) {
                for (const Sudah &x : sudah) if (x.kunci == (ord & 63)) tex = x.v;
                if (!tex.id) sudah.push_back({ord & 63, tex = sampel(pt, r.kali(kuv, r.isi(TV(skala) + 16 * s, 2)))});
            }
        }
        tex = tex.id ? tukar(tex, ae >> 2 & 3) : r.k(1, 4);
        ras = kr < 2 ? tukar(warna[kr], ae & 3) : r.k(0, 4);

        // masukan a, b, c dipotong 8 bit; d apa adanya. id 0 = nol
        auto konst_c = [&]() -> V {
            const uint32_t k = ks & 31;
            if (k < 8) return r.k(pecahan[k] / 255, 3);
            if (k < 12) return V{};
            if (k < 16) return r.isi(TV(konst) + 16 * (k - 12), 3);
            return r.lebar(r.isi(TV(konst) + 16 * (k & 3) + 4 * ((k - 16) >> 2), 1), 3);
        };
        auto konst_a = [&]() -> V {
            const uint32_t k = ks >> 5 & 31;
            if (k < 8) return r.k(pecahan[k] / 255);
            if (k < 16) return V{};
            return r.isi(TV(konst) + 16 * (k & 3) + 4 * ((k - 16) >> 2), 1);
        };
        auto mc = [&](uint32_t k, bool delapan) -> V {
            if (k < 8) return k & 1 ? r.lebar(reg_a(k >> 1, delapan), 3) : reg_c(k >> 1, delapan);
            switch (k) {
            case 8: return r.ambil(tex, {0, 1, 2});
            case 9: return r.ambil(tex, {3, 3, 3});
            case 10: return r.ambil(ras, {0, 1, 2});
            case 11: return r.ambil(ras, {3, 3, 3});
            case 12: return r.k(1, 3);
            case 13: return r.k(128 / 255.f, 3);
            case 14: return konst_c();
            default: return V{};
            }
        };
        auto ma = [&](uint32_t k, bool delapan) -> V {
            if (k < 4) return reg_a(k, delapan);
            return k == 4 ? r.ambil(tex, {3}) : k == 5 ? r.ambil(ras, {3}) : k == 6 ? konst_a() : V{};
        };
        auto campur = [&](V a, V b, V c, V d, uint32_t e, int n, bool samaAB, bool cSatu) {
            // d + bias +- lerp(a, b, c), lalu skala
            V l;
            if (samaAB || !c.id) l = a;
            else if (cSatu) l = b;
            else if (!a.id) l = r.kali(b, c);
            else if (!b.id) l = r.kali(a, r.kurang(r.k(1, n), c));
            else l = r.tambah(a, r.kali(r.kurang(b, a), c));
            const uint32_t bias = e >> 16 & 3, sk = e >> 20 & 3;
            V o = e >> 18 & 1 ? r.kurang(d, l) : r.tambah(d, l);
            if (bias == 1 || bias == 2) o = r.tambah(o, r.k(bias == 1 ? 128 / 255.f : -128 / 255.f, n));
            if (sk && o.id) o = r.kali(o, r.k(sk == 1 ? 2.f : sk == 2 ? 4.f : 0.5f));
            return o.id ? o : r.k(0, n);
        };
        // perbandingan R8 / GR16 / BGR24 dari warna a dan b
        auto gabung = [&](V v, uint32_t mode) {
            const V b = bulat(v.id ? v : r.k(0, 3));
            V x = r.ambil(b, {0});
            if (mode >= 1) x = r.tambah(x, r.kali(r.ambil(b, {1}), r.k(256)));
            if (mode >= 2) x = r.tambah(x, r.kali(r.ambil(b, {2}), r.k(65536)));
            return x;
        };
        const uint32_t ia = ce >> 12 & 15, ib = ce >> 8 & 15, ic = ce >> 4 & 15, id = ce & 15;
        const bool cbanding = (ce >> 16 & 3) == 3, abanding = (ae >> 16 & 3) == 3;
        const uint32_t cm = ce >> 20 & 3, am = ae >> 20 & 3;
        V ca, cb, oc, oa;
        if (cbanding || (abanding && am != 3) || ic != 12) ca = mc(ia, true);
        if (cbanding || (abanding && am != 3) || ic != 15) cb = ib == ia && ca.id ? ca : mc(ib, true);
        const V cc = mc(ic, true), cd = mc(id, false);
        if (!cbanding) oc = campur(ca, cb, cc, cd, ce, 3, ia == ib, ic == 12);
        else if (cc.id) {
            const uint32_t kod = ce >> 18 & 1 ? FOrdEqual : FOrdGreater;
            if (cm == 3) {
                const V x = bulat(ca.id ? ca : r.k(0, 3)), y = bulat(cb.id ? cb : r.k(0, 3));
                V q[3];
                for (uint32_t i = 0; i < 3; i++) q[i] = r.pilih(r.banding(kod, r.ambil(x, {i}), r.ambil(y, {i})), r.ambil(cc, {i}), r.k(0));
                oc = r.tambah(cd, r.rangkai(q[0], q[1], q[2]));
            } else oc = r.tambah(cd, r.pilih(r.banding(kod, gabung(ca, cm), gabung(cb, cm)), cc, r.k(0, 3)));
        } else oc = cd.id ? cd : r.k(0, 3);
        const uint32_t ja = ae >> 13 & 7, jb = ae >> 10 & 7, jc = ae >> 7 & 7, jd = ae >> 4 & 7;
        const V aa = ma(ja, true), ab = ma(jb, true), ac = ma(jc, true), ad = ma(jd, false);
        if (!abanding) oa = campur(aa, ab, ac, ad, ae, 1, ja == jb, false);
        else if (ac.id) {
            const uint32_t kod = ae >> 18 & 1 ? FOrdEqual : FOrdGreater;
            const uint32_t ya = am == 3 ? r.banding(kod, bulat(aa.id ? aa : r.k(0)), bulat(ab.id ? ab : r.k(0))) : r.banding(kod, gabung(ca, am), gabung(cb, am));
            oa = r.tambah(ad, r.pilih(ya, ac, r.k(0)));
        } else oa = ad.id ? ad : r.k(0);
        const bool jc8 = ce >> 19 & 1, ja8 = ae >> 19 & 1;
        C[ce >> 22 & 3] = {jc8 ? r.jepit(oc, 0, 1) : r.jepit(oc, -1024 / 255.f, 1023 / 255.f), jc8};
        A[ae >> 22 & 3] = {ja8 ? r.jepit(oa, 0, 1) : r.jepit(oa, -1024 / 255.f, 1023 / 255.f), ja8};
    }

    // yang ke layar adalah hasil tahap terakhir, ke register mana pun ditulis (karavan latihan menulis ke C0)
    const uint32_t akhir = ntahap ? ntahap - 1 : 0;
    V rgb = reg_c(ntahap ? f[33 + akhir] >> 22 & 3 : 0, true), alfa = reg_a(ntahap ? f[49 + akhir] >> 22 & 3 : 0, true);
    // uji alfa; yang pasti lolos tidak ditulis agar GPU bisa membuang piksel lebih awal
    const uint32_t o0 = f[98] & 7, o1 = f[98] >> 3 & 7, gab = f[98] >> 6 & 3;
    auto tetap = [](uint32_t o) { return o == 0 ? 0 : o == 7 ? 1 : -1; };
    const int t0 = tetap(o0), t1 = tetap(o1);
    int hasil = -1;                                        // -1 = tergantung piksel
    if (t0 >= 0 && t1 >= 0) hasil = gab == 0 ? t0 & t1 : gab == 1 ? t0 | t1 : gab == 2 ? t0 ^ t1 : !(t0 ^ t1);
    else if (gab == 0 && (t0 == 0 || t1 == 0)) hasil = 0;
    else if (gab == 1 && (t0 == 1 || t1 == 1)) hasil = 1;
    if (hasil != 1) {
        uint32_t lolos = 0;
        if (hasil < 0) {
            const V a8 = bulat(alfa);
            auto uji = [&](uint32_t o, size_t ref) {
                static const uint32_t kod[8] = {0, FOrdLess, FOrdEqual, FOrdLessEqual, FOrdGreater, FOrdNotEqual, FOrdGreaterEqual, 0};
                if (!kod[o]) return r.banding(o ? FOrdEqual : FOrdNotEqual, r.k(0), r.k(0));
                return r.banding(kod[o], a8, r.isi(ref, 1));
            };
            if (gab == 0 && t0 == 1) lolos = uji(o1, TV(lain) + 4);
            else if (gab == 0 && t1 == 1) lolos = uji(o0, TV(lain));
            else {
                const uint32_t a = uji(o0, TV(lain)), b = uji(o1, TV(lain) + 4);
                lolos = r.mentah(gab == 0 ? LogicalAnd : gab == 1 ? LogicalOr : gab == 2 ? LogicalNotEqual : LogicalEqual, r.tb, {a, b});
            }
        } else lolos = r.banding(FOrdNotEqual, r.k(0), r.k(0));
        const uint32_t mati = r.baru(), terus = r.baru();
        Rakit::op(r.kode, 247, {terus, 0});
        Rakit::op(r.kode, 250, {lolos, terus, mati});
        Rakit::op(r.kode, 248, {mati});
        Rakit::op(r.kode, 252, {});
        Rakit::op(r.kode, 248, {terus});
    }
    if (const uint32_t kabut = f[118]) {
        const uint32_t fc = r.peubah(Input, r.tf[4]);
        Rakit::op(r.hias, Decorate, {fc, 11, 15});                    // BuiltIn FragCoord
        const V z = r.ambil(V{r.mentah(Load, r.tf[4], {fc}), 4}, {2}), kb = r.isi(TV(kabutp));
        const V a = r.ambil(kb, {0}), b = r.ambil(kb, {1}), c = r.ambil(kb, {2});
        V ze = kabut & 8 ? r.kali(a, z)
                         : r.bagi(r.kali(a, r.k(16777216.f)), r.kurang(b, r.luar(Floor, r.bagi(r.kali(z, r.k(16777215.f)), r.ambil(kb, {3})))));
        V x = r.jepit(r.kurang(ze, c), 0, 1);
        const uint32_t t = kabut & 7;
        if (t >= 6) x = r.kurang(r.k(1), x);
        if (t == 5 || t == 7) x = r.kali(x, x);
        if (t >= 4) x = r.luar(Exp2, r.kali(x, r.k(-8)));
        if (t == 4 || t == 5) x = r.kurang(r.k(1), x);
        rgb = r.tambah(rgb, r.kali(r.kurang(r.isi(TV(kabutw), 3), rgb), x));
    }
    const V simpan = f[117] ? r.isi(TV(lain) + 8, 1) : alfa;
    const uint32_t o = r.lokasi(Output, r.tf[4], 0);
    if (f[117] == 2) {             // campuran memakai alfa asli, yang disimpan alfa tetap: keluaran kedua (dual source)
        const uint32_t d = r.lokasi(Output, r.tf[4], 0);
        Rakit::op(r.hias, Decorate, {o, 32, 0});
        Rakit::op(r.hias, Decorate, {d, 32, 1});
        Rakit::op(r.kode, Store, {d, r.lebar(alfa, 4).id});
    }
    Rakit::op(r.kode, Store, {o, r.rangkai(rgb, simpan).id});
    return r.selesai(false);
}
