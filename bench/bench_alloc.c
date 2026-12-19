/*
 * bench_alloc - нагрузочные тесты аллокатора.
 *
 * Программа использует обычные malloc/free. Какой аллокатор измеряется,
 * определяется снаружи:
 *     ./bench_alloc random 4                                  -> glibc malloc
 *     LD_PRELOAD=build/libmymalloc.so ./bench_alloc random 4  -> наш аллокатор
 *
 * Сценарии:
 *   fixed   - один размер (64 B), цикл malloc/free "в стопку" по 32 штуки
 *   random  - случайные размеры 16..4096 B, рабочий набор 4096 живых блоков
 *   mixed   - как random, но 1% запросов - большие (16 KiB .. 256 KiB)
 *   handoff - производитель/потребитель: один поток выделяет, другой освобождает
 *   large   - только большие блоки 16 KiB .. 512 KiB
 *
 * Вывод одной строкой CSV:
 *   workload,threads,ops,seconds,mops_per_sec,peak_rss_kib,live_peak_kib
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sched.h>
#include <time.h>

static uint64_t rng(uint64_t *s) { uint64_t x = *s; x ^= x << 13; x ^= x >> 7; x ^= x << 17; return *s = x; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static long OPS_PER_THREAD = 4000000;       /* число пар malloc+free на поток */
static _Atomic size_t live_bytes, live_peak;

static void live_add(size_t n)
{
    size_t v = atomic_fetch_add_explicit(&live_bytes, n, memory_order_relaxed) + n;
    size_t p = atomic_load_explicit(&live_peak, memory_order_relaxed);
    while (v > p && !atomic_compare_exchange_weak(&live_peak, &p, v)) {}
}
static void live_sub(size_t n) { atomic_fetch_sub_explicit(&live_bytes, n, memory_order_relaxed); }

static inline void touch(void *p, size_t n) { ((volatile char *)p)[0] = 1; ((volatile char *)p)[n - 1] = 1; }

/*fixed*/
static void *w_fixed(void *arg)
{
    (void)arg;
    void *a[32];
    for (long i = 0; i < OPS_PER_THREAD / 32; i++) {
        for (int j = 0; j < 32; j++) { a[j] = malloc(64); touch(a[j], 64); }
        for (int j = 31; j >= 0; j--) free(a[j]);
    }
    return NULL;
}

/*random / mixed*/
#define WS 4096
static int mixed_mode;
static void *w_random(void *arg)
{
    uint64_t s = 0x1234567ull * ((uintptr_t)arg + 11);
    void *slot[WS] = {0};
    size_t sz[WS] = {0};
    for (long i = 0; i < OPS_PER_THREAD; i++) {
        unsigned k = rng(&s) % WS;
        if (slot[k]) { free(slot[k]); live_sub(sz[k]); }
        uint64_t r = rng(&s);
        size_t n = 16 + (r >> 8) % 4080;
        if (mixed_mode && r % 100 == 0) n = 16384 + (r >> 16) % (240 * 1024);
        slot[k] = malloc(n); sz[k] = n; touch(slot[k], n); live_add(n);
    }
    for (int k = 0; k < WS; k++) if (slot[k]) { free(slot[k]); live_sub(sz[k]); }
    return NULL;
}

/*large*/
static void *w_large(void *arg)
{
    uint64_t s = 777ull * ((uintptr_t)arg + 3);
    void *slot[64] = {0};
    size_t sz[64] = {0};
    for (long i = 0; i < OPS_PER_THREAD / 20; i++) {
        unsigned k = rng(&s) % 64;
        if (slot[k]) { free(slot[k]); live_sub(sz[k]); }
        size_t n = 16384 + rng(&s) % (512 * 1024);
        slot[k] = malloc(n); sz[k] = n; touch(slot[k], n); live_add(n);
    }
    for (int k = 0; k < 64; k++) if (slot[k]) { free(slot[k]); live_sub(sz[k]); }
    return NULL;
}

/*handoff: SPSC-очередь указателей*/
#define QN 4096
typedef struct { _Atomic(void *) q[QN]; _Atomic size_t head, tail; } queue_t;
static void *w_producer(void *arg)
{
    queue_t *Q = arg; uint64_t s = 99;
    for (long i = 0; i < OPS_PER_THREAD; i++) {
        size_t n = 16 + rng(&s) % 1000;
        void *p = malloc(n); touch(p, n);
        size_t t = atomic_load_explicit(&Q->tail, memory_order_relaxed);
        while (t - atomic_load_explicit(&Q->head, memory_order_acquire) >= QN) sched_yield();
        atomic_store_explicit(&Q->q[t % QN], p, memory_order_relaxed);
        atomic_store_explicit(&Q->tail, t + 1, memory_order_release);
    }
    return NULL;
}
static void *w_consumer(void *arg)
{
    queue_t *Q = arg;
    for (long i = 0; i < OPS_PER_THREAD; i++) {
        size_t h = atomic_load_explicit(&Q->head, memory_order_relaxed);
        while (atomic_load_explicit(&Q->tail, memory_order_acquire) == h) sched_yield();
        void *p = atomic_load_explicit(&Q->q[h % QN], memory_order_relaxed);
        atomic_store_explicit(&Q->head, h + 1, memory_order_release);
        free(p);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s fixed|random|mixed|handoff|large [threads] [ops]\n", argv[0]); return 2; }
    const char *w = argv[1];
    int nt = argc > 2 ? atoi(argv[2]) : 1;
    if (argc > 3) OPS_PER_THREAD = atol(argv[3]);
    if (nt < 1) nt = 1;

    pthread_t th[256];
    double t0 = now();
    long total_ops;

    if (!strcmp(w, "handoff")) {
        static queue_t Q;
        pthread_create(&th[0], NULL, w_producer, &Q);
        pthread_create(&th[1], NULL, w_consumer, &Q);
        pthread_join(th[0], NULL); pthread_join(th[1], NULL);
        total_ops = OPS_PER_THREAD; nt = 2;
    } else {
        void *(*fn)(void *);
        long per = OPS_PER_THREAD;
        if (!strcmp(w, "fixed")) fn = w_fixed;
        else if (!strcmp(w, "random")) fn = w_random;
        else if (!strcmp(w, "mixed")) { fn = w_random; mixed_mode = 1; }
        else if (!strcmp(w, "large")) { fn = w_large; per = OPS_PER_THREAD / 20; }
        else { fprintf(stderr, "unknown workload\n"); return 2; }
        for (long i = 0; i < nt; i++) pthread_create(&th[i], NULL, fn, (void *)i);
        for (int i = 0; i < nt; i++) pthread_join(th[i], NULL);
        total_ops = per * nt;
    }
    double dt = now() - t0;
    struct rusage ru; getrusage(RUSAGE_SELF, &ru);
    printf("%s,%d,%ld,%.3f,%.2f,%ld,%zu\n", w, nt, total_ops, dt, total_ops / dt / 1e6,
           ru.ru_maxrss, live_peak / 1024);
    return 0;
}
