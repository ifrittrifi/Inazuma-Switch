// Suara. Pustaka AX milik game berjalan apa adanya (voice, amplop, pemutar musik); hanya DSP yang
// digantikan: tiap 3 ms __AXOutNewFrame dipanggil seperti oleh interupsi audio, lalu parameter block
// (PB) yang disiapkannya dicampur di sini menjadi 96 sampel stereo 32 kHz. Disertakan dari guest.cpp.
// Susunan PB Wii (320 byte) sesuai pencocokan dengan __AXSyncPBs di main.dol.
// Belum ada: efek aux (gema), surround, filter low-pass, speaker Wii Remote.

static inline uint32_t ax_r16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static inline int32_t ax_s16(const uint8_t *p) { return (int16_t)ax_r16(p); }
static inline uint32_t ax_r32(const uint8_t *p) { return (ax_r16(p) << 16) | ax_r16(p + 2); }
static inline void ax_w16(uint8_t *p, uint32_t v) { p[0] = v >> 8; p[1] = v; }
static inline int32_t ax_clamp(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

static void ax_voice(uint8_t *pb, int32_t *left, int32_t *right) {
    const uint32_t format = ax_r16(pb + 112), loop = ax_r32(pb + 114), end = ax_r32(pb + 118);
    const bool looping = ax_r16(pb + 110), stream = ax_r16(pb + 18);
    uint32_t cur = ax_r32(pb + 122), ps = ax_r16(pb + 160);
    int32_t yn1 = ax_s16(pb + 162), yn2 = ax_s16(pb + 164);
    uint32_t ratio = ax_r16(pb + 8) == 2 ? 0x10000u : ax_r32(pb + 166), frac = ax_r16(pb + 170);
    if (ratio > 0x80000u) ratio = 0x80000u;
    int32_t h[4];
    for (int i = 0; i < 4; i++) h[i] = ax_s16(pb + 172 + i * 2);
    bool run = true;
    auto byte_at = [&](uint32_t phys) -> uint32_t {
        const uint8_t *p = guest_ptr(0x80000000u | phys, 1);
        if (!p) { run = false; return 0; }
        return *p;
    };
    auto next = [&]() -> int32_t {
        if (!run) return 0;
        int32_t v;
        if (format == 0) {   // ADPCM DSP: alamat dalam nibble, tiap 16 nibble diawali predictor/scale
            if ((cur & 15) == 0) { ps = byte_at(cur >> 1); cur += 2; }
            const uint32_t b = byte_at(cur >> 1);
            int32_t n = (cur & 1) ? (b & 15) : (b >> 4);
            if (n >= 8) n -= 16;
            const uint32_t k = (ps >> 4) & 7;
            const int32_t c1 = ax_s16(pb + 126 + k * 4), c2 = ax_s16(pb + 128 + k * 4);
            v = ax_clamp(n * (1 << (ps & 15)) + (int32_t)(((int64_t)c1 * yn1 + (int64_t)c2 * yn2 + 1024) >> 11));
        } else if (format == 0x0A) {   // PCM16: alamat dalam sampel
            v = (int16_t)((byte_at(cur * 2) << 8) | byte_at(cur * 2 + 1));
        } else {                       // PCM8: alamat dalam byte
            v = (int8_t)byte_at(cur) * 256;
        }
        yn2 = yn1;
        yn1 = v;
        if (cur != end) cur++;
        // Suara sekali putar yang habis: seperti DSP Wii, posisi dipindah ke alamat loop (penyangga hening)
        // lalu voice berhenti. Pustaka suara game memakai posisi itu untuk tahu suaranya sudah selesai;
        // tanpa ini dialog bersuara menunggu selamanya.
        else if (!looping) { cur = loop; run = false; }
        else {
            cur = loop;
            if (format == 0) {
                ps = ax_r16(pb + 180);
                if (!stream) { yn1 = ax_s16(pb + 182); yn2 = ax_s16(pb + 184); }
            }
        }
        return v;
    };
    int32_t ve = ax_r16(pb + 106), vl = ax_r16(pb + 20), vr = ax_r16(pb + 24);
    const int32_t dve = ax_s16(pb + 108), dl = ax_s16(pb + 22), dr = ax_s16(pb + 26);
    auto ramp = [](int32_t &v, int32_t d) { v += d; if (v < 0) v = 0; if (v > 0xFFFF) v = 0xFFFF; };
    for (int i = 0; i < 96 && run; i++) {
        for (frac += ratio; frac >= 0x10000u; frac -= 0x10000u) { h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = next(); }
        const int32_t s = h[2] + (int32_t)(((int64_t)(h[3] - h[2]) * frac) >> 16);
        const int32_t e = (int32_t)(((int64_t)s * ve) >> 15);
        left[i] += (int32_t)(((int64_t)e * vl) >> 15);
        right[i] += (int32_t)(((int64_t)e * vr) >> 15);
        ramp(ve, dve); ramp(vl, dl); ramp(vr, dr);
    }
    ax_w16(pb + 16, run);
    ax_w16(pb + 20, vl); ax_w16(pb + 24, vr); ax_w16(pb + 106, ve);
    ax_w16(pb + 122, cur >> 16); ax_w16(pb + 124, cur);
    ax_w16(pb + 160, ps); ax_w16(pb + 162, yn1); ax_w16(pb + 164, yn2);
    ax_w16(pb + 170, frac);
    for (int i = 0; i < 4; i++) ax_w16(pb + 172 + i * 2, h[i]);
}

static bool ax_ready() { return MemoryInline::Read32Slow(kAXSiap) == 1; }   // AXInit selesai

static uint32_t g_axFrames;

static void ax_frame(CpuContext *c) {
    const uint64_t t0 = host_us();
    g_axFrames++;
    ios_reply(c, kAXOutNewFrame, 0, 0);   // __AXOutNewFrame: callback game lalu sinkron VPB -> PB
    const uint32_t base = MemoryInline::Read32Slow(kAXPB), count = MemoryInline::Read32Slow(kAXJumlahVoice);
    int32_t left[96] = {}, right[96] = {};
    int active = 0;
    for (uint32_t i = 0; base && i < count && i < 96; i++) {
        uint8_t *pb = const_cast<uint8_t *>(guest_ptr(base + i * 320, 320));
        if (pb && ax_r16(pb + 16) == 1) { ax_voice(pb, left, right); active++; }
    }
    static bool heard;
    if (active && !heard) { heard = true; host_log("[suara] voice pertama berbunyi"); }
    int16_t out[192];
    for (int i = 0; i < 96; i++) { out[i * 2] = ax_clamp(left[i]); out[i * 2 + 1] = ax_clamp(right[i]); }
    host_audio(out, 96);
    g_perf[PERF_AUDIO] += host_us() - t0;
}

// Video Mobiclip tidak lewat AX: pemutarnya mengganti callback AI DMA dan menyodorkan penampungnya sendiri
// lewat AIInitDMA. Penampung yang sudah disodorkan diputar, lalu callback-nya meminta penampung berikutnya.
static uint32_t g_aiAlamat, g_aiPanjang;
static bool ai_video() {
    const uint32_t cb = MemoryInline::Read32Slow(kAIDCallback);
    return cb && cb != kAXOutAiCallback;
}
// Laju suara tertulis di berkas videonya (MOGetAudioFrequency): logo Level-5 48 kHz, video pembuka 32 kHz.
static uint32_t ai_laju() {
    const uint32_t f = MemoryInline::Read32Slow(kVideoFrekuensi);
    return f >= 16000 && f <= 48000 ? f : 32000;
}
static void ai_frame(CpuContext *c) {
    const uint32_t n = std::min<uint32_t>(g_aiPanjang / 4, 8192);
    if (const uint8_t *p = n ? guest_ptr(0x80000000u | g_aiAlamat, n * 4) : nullptr) {
        static int16_t out[16384 * 2];
        static int32_t lalu[2];
        static uint32_t pos;                             // 16.16, dari laju berkas ke 32 kHz milik cincin suara
        const uint32_t langkah = uint32_t((uint64_t(ai_laju()) << 16) / 32000);
        uint32_t k = 0;
        for (uint32_t i = 0; i < n; i++) {
            const int32_t kini[2] = {ax_s16(p + i * 4 + 2), ax_s16(p + i * 4)};   // urutan AI: kanan, kiri
            for (; pos < 0x10000u && k < 16384; pos += langkah, k++)
                for (int s = 0; s < 2; s++) out[k * 2 + s] = int16_t(lalu[s] + (((kini[s] - lalu[s]) * int64_t(pos)) >> 16));
            pos -= 0x10000u;
            lalu[0] = kini[0]; lalu[1] = kini[1];
        }
        host_audio(out, int(k));
    } else {
        static const int16_t hening[192] = {};
        host_audio(hening, 96);
    }
    ios_reply(c, MemoryInline::Read32Slow(kAIDCallback), 0, 0);
}
// Pemutar video mendekode satu gambar tiap satu penampung suara habis, jadi jadwal callback ini menentukan kelancaran
// gambarnya. Penampung diminta menurut waktu sebenarnya dan tepat pada retrace, bukan menurut sisa cadangan pemutar host
// (turunnya bertangga 21 ms, dua gambar selesai berdekatan dan yang pertama tidak pernah tampil).
static void video_suara(CpuContext *c) {
    static uint64_t jatuh;
    if (!ai_video()) { jatuh = 0; return; }
    const uint64_t kini = host_us();
    if (!jatuh || kini > jatuh + 200000) jatuh = kini;
    for (int i = 0; i < 6 && ai_video() && jatuh <= kini + 8333; i++) {
        const uint32_t n = std::min<uint32_t>(g_aiPanjang / 4, 8192);
        uint64_t lama = n ? uint64_t(n) * 1000000 / ai_laju() : 3000;
        const int sisa = host_audio_level();             // jam pemutar host sedikit berbeda: kejar atau tahan 2%
        if (sisa < 2200) lama = lama * 49 / 50;
        else if (sisa > 4200) lama = lama * 51 / 50;
        jatuh += lama;
        ai_frame(c);
    }
}
static void suara_frame(CpuContext *c) { ax_frame(c); }

// frame AX = 3 ms; 5 detik lancar kira-kira 1667 frame
static void ax_report() {
    host_log("[suara] frame_ax=%u waktu_ax_ms=%llu cadangan=%d", g_axFrames,
             (unsigned long long)(g_perf[PERF_AUDIO] / 1000), host_audio_level());
}
