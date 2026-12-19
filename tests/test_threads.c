/*
 * Многопоточный стресс-тест. Каждый блок хранит свой размер и заполнен
 * шаблоном; блоки передаются между потоками через "почтовые ящики", поэтому
 * освобождает их не тот поток, который выделил (межпоточный free).
 */
#include "mymalloc.h"
#include "test_util.h"
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#define NTHREADS 8
#define ITERS    200000
#define SLOTS    256
#define MAILBOX  1024

static _Atomic(void *) mailbox[MAILBOX];

static void stamp(void *p, size_t n, unsigned char v)
{
    memcpy(p, &n, sizeof n);
    memset((char *)p + sizeof n, v, n - sizeof n);
}
static void verify(void *p)
{
    size_t n; memcpy(&n, p, sizeof n);
    CHECK(n >= sizeof n && n <= 300000);
    CHECK(mm_malloc_usable_size(p) >= n);
    unsigned char v = ((unsigned char *)p)[sizeof n];
    for (size_t i = sizeof n; i < n; i++) CHECK(((unsigned char *)p)[i] == v);
}

static size_t pick_size(uint64_t *s)
{
    uint64_t r = rng_next(s);
    if (r % 1000 == 0) return 10000 + r % 250000;       /* редко - большой блок */
    return sizeof(size_t) + 1 + (r >> 8) % 4000;
}

static void *worker(void *arg)
{
    uint64_t seed = 0x9E3779B97F4A7C15ull * ((uintptr_t)arg + 1);
    void *mine[SLOTS] = {0};
    for (int i = 0; i < ITERS; i++) {
        uint64_t r = rng_next(&seed);
        unsigned s = r % SLOTS;
        if (mine[s]) {
            verify(mine[s]);
            if (r & 0x100) {                                    /* отдать другому потоку */
                void *old = atomic_exchange(&mailbox[(r >> 16) % MAILBOX], mine[s]);
                if (old) { verify(old); mm_free(old); }
            } else {
                mm_free(mine[s]);
            }
            mine[s] = NULL;
        } else {
            size_t n = pick_size(&seed);
            mine[s] = mm_malloc(n);
            CHECK(mine[s]);
            stamp(mine[s], n, (unsigned char)(r >> 40));
        }
    }
    for (int s = 0; s < SLOTS; s++) if (mine[s]) { verify(mine[s]); mm_free(mine[s]); }
    return NULL;
}

int main(void)
{
    /* Несколько "волн" потоков: проверяем и сброс кэша при завершении потока. */
    for (int wave = 0; wave < 3; wave++) {
        pthread_t t[NTHREADS];
        for (long i = 0; i < NTHREADS; i++) pthread_create(&t[i], NULL, worker, (void *)(i + wave * 100));
        for (int i = 0; i < NTHREADS; i++) pthread_join(t[i], NULL);
    }
    for (int i = 0; i < MAILBOX; i++) {
        void *p = atomic_exchange(&mailbox[i], NULL);
        if (p) { verify(p); mm_free(p); }
    }
    mm_stats_t s; mm_get_stats(&s);
    printf("threads ok (spans +%lu/-%lu, refills %lu, flushes %lu)\n",
           (unsigned long)s.spans_created, (unsigned long)s.spans_released,
           (unsigned long)s.refills, (unsigned long)s.flushes);
    return 0;
}
