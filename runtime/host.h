// Antarmuka C antara kode guest (clang) dan sisi Switch (devkitA64 GCC).
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void host_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Menghentikan thread guest setelah kesalahan fatal; tidak pernah kembali. */
void host_guest_halt(void) __attribute__((noreturn));
const uint8_t *guest_ptr(uint32_t addr, uint32_t len);   /* NULL bila di luar RAM */
int guest_load_dol(const char *path);
int guest_load_fst(const char *fstPath, const char *gameDir);   /* sesudah load_dol */
void guest_run(void);
void guest_idle_tick(void);                               /* retrace saat penjadwal menganggur */
void guest_status(void);                                  /* tulis posisi terakhir ke log */

/* pengukur waktu (mikrodetik, akumulasi): siapkan vertex/tekstur, rekam perintah GPU, baca disc, menunggu retrace */
enum { PERF_DRAW, PERF_SHOW, PERF_DISC, PERF_WAIT, PERF_AUDIO, PERF_GXWAIT, PERF_GPU, PERF_N };
extern uint64_t g_perf[PERF_N];
uint64_t host_us(void);

/* keluaran suara: stereo 16-bit 32 kHz */
void host_audio(const int16_t *lr, int frames);
int host_audio_level(void);   /* sampel yang masih mengantre untuk diputar */

/* keadaan gamepad sebagai tombol/stik Classic Controller (stik -1..1, atas positif) */
typedef struct { uint32_t buttons; float lx, ly, rx, ry; } HostPad;
void host_pad_get(HostPad *out);


void gx_write(const uint8_t *data, uint32_t len);         /* byte FIFO, urutan big-endian */
/* pengurai berjalan di inti CPU sendiri: gx_flush menyerahkan sisa byte, gx_draw_done menunggu GPU tiruan */
void gx_flush(void);
void gx_draw_done(void);
uint64_t gx_kirim(void);                                  /* serahkan sisa byte; hasilnya untuk gx_sudah */
int gx_sudah(uint64_t kiriman);                           /* 1 bila semua sampai kiriman itu selesai diurai */
typedef struct {
    uint64_t bytes, draws, vertices, xf_loads, bp_loads, cp_loads, display_lists, frames, errors;
    uint32_t clear_rgba;                                  /* 0xRRGGBBAA dari BP 0x4F/0x50 */
} GxStats;
void gx_get_stats(GxStats *out);
void gx_reset(void);
uint64_t gx_tunggu_layar(void);                           /* mikrodetik pengurai menunggu GPU/layar */
/* ukuran EFB; frame diambil lewat gx_take_frame (gx_frame.h) */
#define GX_WIDTH 640
#define GX_HEIGHT 528
#ifdef __cplusplus
}
#endif
