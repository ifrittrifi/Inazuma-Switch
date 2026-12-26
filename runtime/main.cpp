// Sisi Switch: log ke SD, thread guest, dan tampilan status lewat MesaBO2.
// Layar: hitam = guest berjalan tanpa frame, merah = guest berhenti, selain itu gambar game.
// Kontrol: gamepad Switch = Classic Controller. Tahan + dan - selama 1 detik untuk keluar. Log: sdmc:/switch/Inazuma-Switch/Inazuma-Switch.log
#include "host.h"
#include "config.h"
#include "gpu.h"
#include <mesabo2/mesabo2.h>
#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <algorithm>

static_assert(MESABO2_FRAMES_IN_FLIGHT <= GPU_SLOTS, "slot kurang");

static FILE *g_log;
static Mutex g_logLock;
static volatile int g_halted;

extern "C" void host_log(const char *fmt, ...) {
    mutexLock(&g_logLock);
    if (g_log) {
        va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
        fputc('\n', g_log);
        // Menulis ke kartu SD tiap baris membuat game tersendat: disimpan dulu di memori, dikirim tiap detik
        // oleh loop utama. Laporan macet dan crash langsung ditulis.
        if (!strncmp(fmt, "[crash]", 7) || !strncmp(fmt, "[fatal]", 7) || !strncmp(fmt, "[macet]", 7)) fflush(g_log);
    }
    mutexUnlock(&g_logLock);
}
static void log_kirim() {
    mutexLock(&g_logLock);
    if (g_log) fflush(g_log);
    mutexUnlock(&g_logLock);
}
extern "C" void host_guest_halt(void) { g_halted = 1; log_kirim(); for (;;) svcSleepThread(1000000000ull); }

extern "C" {
alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
void __libnx_exception_handler(ThreadExceptionDump *d) {
    host_log("[crash] tipe=0x%X pc=0x%lX lr=0x%lX far=0x%lX basis=%p", d->error_desc, d->pc.x, d->lr.x, d->far.x, (void *)&host_log);
    guest_status();
    log_kirim();
    svcExitProcess();
}
}

// suara: thread guest menaruh sampel 32 kHz di cincin, thread audio mengubahnya ke 48 kHz (audout)
#define SUARA_CINCIN 16384   // sampel stereo, pangkat dua (sekitar setengah detik)
static int16_t g_ring[SUARA_CINCIN][2];
static u32 g_ringW, g_ringR;
static Mutex g_ringLock;
static volatile u32 g_underrun;
extern "C" int host_audio_level(void) {
    mutexLock(&g_ringLock);
    const int n = (int)(g_ringW - g_ringR);
    mutexUnlock(&g_ringLock);
    return n;
}
extern "C" void host_audio(const int16_t *lr, int frames) {
    mutexLock(&g_ringLock);
    for (int i = 0; i < frames; i++) {
        if (g_ringW - g_ringR >= 9600) g_ringR = g_ringW - 4800;   // tunda maksimal 300 ms
        g_ring[g_ringW % SUARA_CINCIN][0] = lr[i * 2];
        g_ring[g_ringW % SUARA_CINCIN][1] = lr[i * 2 + 1];
        g_ringW++;
    }
    mutexUnlock(&g_ringLock);
}
static void audio_thread(void *) {
    static AudioOutBuffer buf[4];
    alignas(0x1000) static int16_t data[4][2048];   // 1024 sampel stereo per penampung
    for (int i = 0; i < 4; i++) {
        memset(&buf[i], 0, sizeof buf[i]);
        buf[i].buffer = data[i];
        buf[i].buffer_size = buf[i].data_size = sizeof data[i];
        audoutAppendAudioOutBuffer(&buf[i]);
    }
    u32 pos = 0;   // posisi pecahan (16.16) untuk 32 kHz -> 48 kHz
    bool playing = false;   // sesudah kehabisan, tunggu cadangan 60 ms agar tidak putus-putus kecil
    for (;;) {
        AudioOutBuffer *done = NULL;
        u32 n = 0;
        if (R_FAILED(audoutWaitPlayFinish(&done, &n, UINT64_MAX)) || !done) continue;
        int16_t *out = (int16_t *)done->buffer;
        mutexLock(&g_ringLock);
        for (int i = 0; i < 1024; i++) {
            if (!playing && g_ringW - g_ringR >= 1920) playing = true;
            if (playing && g_ringW - g_ringR < 2) { playing = false; g_underrun++; }
            const bool have = playing;
            for (int k = 0; k < 2; k++) {
                const int a = have ? g_ring[g_ringR % SUARA_CINCIN][k] : 0, b = have ? g_ring[(g_ringR + 1) % SUARA_CINCIN][k] : 0;
                out[i * 2 + k] = a + (((b - a) * (int)(pos >> 1)) >> 15);
            }
            if (!have) continue;
            pos += 43691;   // 32000 / 48000
            g_ringR += pos >> 16;
            pos &= 0xFFFF;
        }
        mutexUnlock(&g_ringLock);
        audoutAppendAudioOutBuffer(done);
    }
}

// gamepad dibaca thread utama, dipakai thread guest
static HostPad g_padState;
static Mutex g_padLock;
extern "C" void host_pad_get(HostPad *out) {
    mutexLock(&g_padLock);
    *out = g_padState;
    mutexUnlock(&g_padLock);
}
static void pad_publish(PadState *pad) {
    // {tombol Switch, bit WPAD_CLASSIC}: posisi tombol sama dengan Classic Controller
    static const struct { u64 sw; uint32_t wii; } MAP[] = {
        {HidNpadButton_Up, 0x0001}, {HidNpadButton_Left, 0x0002}, {HidNpadButton_ZR, 0x0004}, {HidNpadButton_X, 0x0008},
        {HidNpadButton_A, 0x0010}, {HidNpadButton_Y, 0x0020}, {HidNpadButton_B, 0x0040}, {HidNpadButton_ZL, 0x0080},
        {HidNpadButton_R, 0x0200}, {HidNpadButton_Plus, 0x0400}, {HidNpadButton_Minus, 0x1000}, {HidNpadButton_L, 0x2000},
        {HidNpadButton_Down, 0x4000}, {HidNpadButton_Right, 0x8000}};
    const u64 held = padGetButtons(pad);
    const HidAnalogStickState l = padGetStickPos(pad, 0), r = padGetStickPos(pad, 1);
    HostPad p{};
    for (const auto &m : MAP)
        if (held & m.sw) p.buttons |= m.wii;
    p.lx = l.x / 32767.0f; p.ly = l.y / 32767.0f; p.rx = r.x / 32767.0f; p.ry = r.y / 32767.0f;
    mutexLock(&g_padLock);
    g_padState = p;
    mutexUnlock(&g_padLock);
}

// inti 1: tidak berebut dengan thread utama (inti 0) yang menampilkan layar
static void guest_thread(void *) { guest_run(); g_halted = 1; }

// nomor commit yang dibangun (diisi tools/switch_build.sh), agar log menunjukkan versi NRO
#ifndef INA_VERSI
#define INA_VERSI lokal
#endif
#define INA_TEKS2(x) #x
#define INA_TEKS(x) INA_TEKS2(x)

#include "profil.inc"

int main(int, char **) {
    g_log = fopen(INA_DIR "/Inazuma-Switch.log", "w");
    if (g_log) setvbuf(g_log, NULL, _IOFBF, 1 << 16);
    host_log("Inazuma Eleven GO Strikers 2013, versi " INA_TEKS(INA_VERSI));
    MesaBo2Config cfg{};
    const bool dock = appletGetOperationMode() == AppletOperationMode_Console;
    const Config &setelan = config();
    const int skala = setelan.resolusi ? setelan.resolusi : dock ? 3 : 2;
    cfg.app_name = "Inazuma-Switch";
    cfg.width = dock ? 1920 : 1280; cfg.height = dock ? 1080 : 720;
    static const VkPhysicalDeviceFeatures fitur = [] { VkPhysicalDeviceFeatures f{}; f.textureCompressionBC = VK_TRUE; return f; }();
    cfg.features = &fitur;
    cfg.fps_counter = 1;
    mkdir(INA_DIR "/cache", 0777);
    mesabo2_guard_init(INA_DIR "/cache");
    MesaBo2Context vk{};
    int err = mesabo2_init(&cfg, &vk);
    host_log("mesabo2_init=%d gpu=%s", err, err ? "-" : vk.gpu_name);

    const bool gpu = !err && gpu_init({vk.instance, vk.physical_device, vk.device, vk.gipa, vk.gdpa,
                                       mesabo2_guard_blocked, mesabo2_guard_begin, mesabo2_guard_end}, skala, INA_DIR "/cache/pipeline.bin");
    host_log("renderer_gpu=%d format=%d", gpu, err ? 0 : (int)vk.format);
    GxFrame frame;
    uint64_t shown = 0;

    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);

    static Thread ta;
    Result ra = audoutInitialize();
    if (R_SUCCEEDED(ra)) ra = audoutStartAudioOut();
    if (R_SUCCEEDED(ra)) ra = threadCreate(&ta, audio_thread, NULL, NULL, 0x10000, 0x2B, 2);
    if (R_SUCCEEDED(ra)) ra = threadStart(&ta);
    host_log("suara=0x%X", ra);

    // Profil CPU menjeda thread game dan grafis tiap 2 ms, jadi hanya jalan bila diminta (config.toml: profil = 1)
    static Thread tp;
    if (setelan.profil) {
        Result rp = threadCreate(&tp, profil_thread, NULL, NULL, 0x10000, 0x2B, 2);   // di atas pengurai gambar
        if (R_SUCCEEDED(rp)) rp = threadStart(&tp);
        host_log("profil=0x%X", rp);
    }

    Thread t;
    int started = 0;
    gx_reset();
    if (R_SUCCEEDED(romfsInit()) && guest_load_dol("romfs:/main.dol") == 0) {
        guest_load_fst(INA_DIR "/game/sys/fst.bin", INA_DIR "/game/files");
        Result rc = threadCreate(&t, guest_thread, NULL, NULL, 8 << 20, 0x2C, 1);
        if (R_SUCCEEDED(rc) && R_SUCCEEDED(threadStart(&t))) started = 1;
        else host_log("thread guest gagal: 0x%X", rc);
    }
    if (!started) g_halted = 1;

    u64 tick = 0;
    int quit = 0;
    while (appletMainLoop()) {
        padUpdate(&pad);
        pad_publish(&pad);
        const u64 combo = HidNpadButton_Plus | HidNpadButton_Minus;
        quit = (padGetButtons(&pad) & combo) == combo ? quit + 1 : 0;
        if (quit >= 60) break;
        // tekan kedua stik (L3 + R3): catat rincian gambar satu adegan ke log, untuk melacak bug grafis
        const u64 stik = HidNpadButton_StickL | HidNpadButton_StickR;
        if ((padGetButtons(&pad) & stik) == stik && (padGetButtonsDown(&pad) & stik)) {
            host_log("[rekam] mulai");
            g_dump_draws = 600;
        }
        if (tick % 60 == 0) log_kirim();
        if (++tick % 300 == 0 && tick <= 36000) {
            guest_status();
            host_log("[layar] putaran=%llu frame_game_ditampilkan=%llu suara_putus=%u", (unsigned long long)tick, (unsigned long long)shown, (unsigned)g_underrun);
        }
        if (err) { svcSleepThread(16000000); continue; }
        MesaBo2Frame f;
        if (mesabo2_begin_frame(&vk, &f) != 0) continue;
        if (g_halted) mesabo2_clear(&vk, &f, 0.5f, 0.0f, 0.0f, 1.0f);
        else {
            // CPU sudah menyiapkan daftar perintah; di sini hanya direkam, pikselnya dikerjakan GPU
            // Game 30 fps di layar 60 Hz: tiap frame ditahan 2 penyegaran. Tanpa ini selisih waktu kecil
            // membuatnya tampil 1, 3, 1, 3 kali, terlihat sebagai gerakan patah-patah halus.
            static uint64_t diambil;
            static unsigned irama[4];   // berapa frame yang tampil 1, 2, 3, atau 4+ penyegaran
            const bool tahan = gx_frame_interval_us() > 28000 && tick + 1 - diambil < 2;
            const bool fresh = !tahan && gx_take_frame(frame);
            if (fresh) {
                const uint64_t lama = tick + 1 - diambil;
                if (lama >= 1) irama[lama > 4 ? 3 : lama - 1]++;
                diambil = tick + 1;
            }
            if (tick % 300 == 0 && tick <= 36000) {
                host_log("[irama] 1x=%u 2x=%u 3x=%u 4x+=%u jarak_game_us=%u", irama[0], irama[1], irama[2], irama[3], (unsigned)gx_frame_interval_us());
                irama[0] = irama[1] = irama[2] = irama[3] = 0;
            }
            const uint64_t t0 = host_us();
            if (!gpu_record(f.cmd, f.frame_slot, f.image, vk.extent, setelan.lebar, fresh ? &frame : nullptr))
                mesabo2_clear(&vk, &f, 0.0f, 0.0f, 0.0f, 1.0f);   // hitam, seperti Wii
            g_perf[PERF_SHOW] += host_us() - t0;
            shown += fresh;
        }
        mesabo2_end_frame(&vk, &f);
        if (tick % 1800 == 0) gpu_simpan_cache();
    }
    guest_status();
    gpu_simpan_cache();
    if (g_log) fclose(g_log);
    svcExitProcess();   // thread guest tidak bisa dihentikan dengan aman
}
