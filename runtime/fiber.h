// Tumpukan terpisah untuk tiap thread game. Semuanya berjalan bergantian di satu thread host; perpindahannya hanya
// menukar register, tanpa kernel. Tumpukan yang dilepas dipakai lagi.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct Fiber Fiber;
Fiber *fiber_adopt(void);                                 /* thread host yang sedang berjalan */
Fiber *fiber_new(void (*fn)(void *), void *arg);          /* NULL bila memori habis; fn tidak boleh kembali */
void fiber_switch(Fiber *from, Fiber *to);                /* kembali saat `from` dipilih lagi */
void fiber_free(Fiber *f);                                /* bukan yang sedang berjalan */
#ifdef __cplusplus
}
#endif
