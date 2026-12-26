// Thread host yang berjalan bergantian (hanya satu aktif), untuk menampung thread game.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct Fiber Fiber;
Fiber *fiber_adopt(void);                                 /* thread yang sedang berjalan */
Fiber *fiber_new(void (*fn)(void *), void *arg);          /* NULL bila gagal */
void fiber_switch(Fiber *from, Fiber *to);                /* kembali saat `from` dipilih lagi */
#ifdef __cplusplus
}
#endif
