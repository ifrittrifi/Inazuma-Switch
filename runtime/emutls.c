// thread_local pada objek clang (-femulated-tls). TPIDR_EL0 tidak dipakai di Switch.
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { size_t size, align; uintptr_t index; void *templ; } Control;
static uintptr_t next_index;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct { uintptr_t n; void *p[]; } Block;
// Dipanggil di hampir setiap panggilan fungsi game, jadi tidak boleh mengunci: slot libnx dibaca
// langsung. (pthread_once di libnx mengunci mutex setiap kali dipanggil.)
#ifdef __SWITCH__
int32_t threadTlsAlloc(void (*destructor)(void *));
void *threadTlsGet(int32_t slot);
void threadTlsSet(int32_t slot, void *value);
static int32_t slot = -1;
static void make_slot(void) { if (slot < 0 && (slot = threadTlsAlloc(NULL)) < 0) abort(); }
#define block_get() ((Block *)threadTlsGet(slot))
#define block_set(b) threadTlsSet(slot, b)
#else
static pthread_key_t slot;
static int slot_ready;
static void make_slot(void) { if (!slot_ready) { pthread_key_create(&slot, NULL); slot_ready = 1; } }
#define block_get() ((Block *)pthread_getspecific(slot))
#define block_set(b) pthread_setspecific(slot, b)
#endif
void *__emutls_get_address(Control *c) {
    uintptr_t i = __atomic_load_n(&c->index, __ATOMIC_ACQUIRE);
    if (!i) {
        pthread_mutex_lock(&lock);
        make_slot();   // selesai sebelum index terlihat thread lain
        i = c->index;
        if (!i) { i = ++next_index; __atomic_store_n(&c->index, i, __ATOMIC_RELEASE); }
        pthread_mutex_unlock(&lock);
    }
    Block *b = block_get();
    if (!b || b->n < i) {
        uintptr_t n = i + 32, old = b ? b->n : 0;
        b = realloc(b, sizeof(Block) + n * sizeof(void *));
        if (!b) abort();
        memset(b->p + old, 0, (n - old) * sizeof(void *));
        b->n = n;
        block_set(b);
    }
    if (!b->p[i - 1]) {
        size_t a = c->align < 16 ? 16 : c->align;
        void *m = aligned_alloc(a, (c->size + a - 1) / a * a);
        if (!m) abort();
        if (c->templ) memcpy(m, c->templ, c->size); else memset(m, 0, c->size);
        b->p[i - 1] = m;
    }
    return b->p[i - 1];
}
