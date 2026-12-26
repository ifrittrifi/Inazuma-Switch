#include "fiber.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

struct Fiber {
    pthread_t thread;
    pthread_cond_t cv;
    bool go;
    void (*fn)(void *);
    void *arg;
};
static pthread_mutex_t g_baton = PTHREAD_MUTEX_INITIALIZER;
pthread_t g_fiberRunning;   // dipakai simulasi untuk mengambil sampel thread yang aktif
#ifdef __SWITCH__
volatile uint32_t g_fiberHandle;   // handle thread guest yang sedang memegang giliran (untuk profil)
#endif
static void mark_running() {
    g_fiberRunning = pthread_self();
#ifdef __SWITCH__
    g_fiberHandle = threadGetCurHandle();
#endif
}

static void wait_turn(Fiber *f) {   // dipanggil dengan g_baton terkunci
    while (!f->go) pthread_cond_wait(&f->cv, &g_baton);
    f->go = false;
    mark_running();
}
static void *entry(void *p) {
    Fiber *f = static_cast<Fiber *>(p);
#ifdef __SWITCH__
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1);
#endif
    pthread_mutex_lock(&g_baton);
    wait_turn(f);
    pthread_mutex_unlock(&g_baton);
    f->fn(f->arg);
    return nullptr;
}
static Fiber *alloc() {
    Fiber *f = static_cast<Fiber *>(calloc(1, sizeof(Fiber)));
    if (f) pthread_cond_init(&f->cv, nullptr);
    return f;
}
Fiber *fiber_adopt(void) {
    Fiber *f = alloc();
    if (f) { f->thread = pthread_self(); mark_running(); }
    return f;
}
Fiber *fiber_new(void (*fn)(void *), void *arg) {
    Fiber *f = alloc();
    if (!f) return nullptr;
    f->fn = fn;
    f->arg = arg;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 2u << 20);
    const int err = pthread_create(&f->thread, &at, entry, f);
    pthread_attr_destroy(&at);
    if (err) { free(f); return nullptr; }
    return f;
}
void fiber_switch(Fiber *from, Fiber *to) {
    pthread_mutex_lock(&g_baton);
    to->go = true;
    pthread_cond_signal(&to->cv);
    wait_turn(from);
    pthread_mutex_unlock(&g_baton);
}
