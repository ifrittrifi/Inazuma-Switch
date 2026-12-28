#include "fiber.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

struct Fiber {
    void *sp;             // puncak tumpukan saat tidak berjalan; register tersimpan di sana
    uint8_t *tumpukan;    // NULL untuk thread host asli
    Fiber *lagi;          // rantai yang bebas
};
constexpr size_t kTumpukan = 2u << 20;
static Fiber *g_bebas;
pthread_t g_fiberRunning;   // dipakai simulasi untuk mengambil sampel thread guest
#ifdef __SWITCH__
volatile uint32_t g_fiberHandle;   // handle thread guest (untuk profil)
#endif

// ina_tukar(&sp_lama, sp_baru): simpan register yang wajib dijaga fungsi, ganti tumpukan, ambil register tujuan.
// Mode angka pecahan (FPCR/MXCSR) diatur pemanggil karena mengikuti FPSCR game.
extern "C" void ina_tukar(void **simpan, void *baru);
extern "C" void ina_mulai(void);
#if defined(__aarch64__)
__asm__(R"(
    .text
    .balign 16
    .global ina_tukar
    .type ina_tukar, %function
ina_tukar:
    sub sp, sp, #160
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8,  d9,  [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8,  d9,  [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #160
    ret
    .size ina_tukar, .-ina_tukar
    .global ina_mulai
    .type ina_mulai, %function
ina_mulai:
    .cfi_startproc
    .cfi_undefined x30
    mov x0, x20
    blr x19
    brk #0
    .cfi_endproc
    .size ina_mulai, .-ina_mulai
)");
static void *siapkan(uint8_t *puncak, void (*fn)(void *), void *arg) {
    uint64_t *s = reinterpret_cast<uint64_t *>(puncak - 160);
    for (int i = 0; i < 20; i++) s[i] = 0;
    s[0] = reinterpret_cast<uint64_t>(fn);          // x19
    s[1] = reinterpret_cast<uint64_t>(arg);         // x20
    s[11] = reinterpret_cast<uint64_t>(ina_mulai);  // x30
    return s;
}
#elif defined(__x86_64__)
__asm__(R"(
    .text
    .balign 16
    .global ina_tukar
    .type ina_tukar, @function
ina_tukar:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
    .size ina_tukar, .-ina_tukar
    .global ina_mulai
    .type ina_mulai, @function
ina_mulai:
    .cfi_startproc
    .cfi_undefined rip
    movq %r12, %rdi
    call *%rbx
    ud2
    .cfi_endproc
    .size ina_mulai, .-ina_mulai
)");
static void *siapkan(uint8_t *puncak, void (*fn)(void *), void *arg) {
    uint64_t *s = reinterpret_cast<uint64_t *>(puncak - 72);   // sesudah `ret` tumpukan kelipatan 16
    for (int i = 0; i < 8; i++) s[i] = 0;
    s[3] = reinterpret_cast<uint64_t>(arg);         // r12
    s[4] = reinterpret_cast<uint64_t>(fn);          // rbx
    s[6] = reinterpret_cast<uint64_t>(ina_mulai);
    return s;
}
#else
#error "belum ada perpindahan tumpukan untuk prosesor ini"
#endif

Fiber *fiber_adopt(void) {
    g_fiberRunning = pthread_self();
#ifdef __SWITCH__
    g_fiberHandle = threadGetCurHandle();
#endif
    return static_cast<Fiber *>(calloc(1, sizeof(Fiber)));
}
Fiber *fiber_new(void (*fn)(void *), void *arg) {
    Fiber *f = g_bebas;
    if (f) g_bebas = f->lagi;
    else {
        if (!(f = static_cast<Fiber *>(calloc(1, sizeof(Fiber))))) return nullptr;
        if (!(f->tumpukan = static_cast<uint8_t *>(aligned_alloc(4096, kTumpukan)))) { free(f); return nullptr; }
    }
    f->lagi = nullptr;
    f->sp = siapkan(f->tumpukan + kTumpukan, fn, arg);
    return f;
}
void fiber_switch(Fiber *from, Fiber *to) { ina_tukar(&from->sp, to->sp); }
void fiber_free(Fiber *f) {
    if (!f || !f->tumpukan) return;
    f->lagi = g_bebas;
    g_bebas = f;
}
