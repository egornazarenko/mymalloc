/* Тесты корректности однопоточного поведения: malloc/calloc/realloc/memalign. */
#include "mymalloc.h"
#include "test_util.h"
#include <errno.h>
#include <string.h>

static void fill(unsigned char *p, size_t n, unsigned char v) { memset(p, v, n); }
static int  check(const unsigned char *p, size_t n, unsigned char v)
{
    for (size_t i = 0; i < n; i++) if (p[i] != v) return 0;
    return 1;
}

static void test_sizes(void)
{
    static const size_t sizes[] = {0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 100, 128, 129, 1000,
        1024, 1025, 4096, 8191, 8192, 8193, 10000, 65535, 65536, 100000, 1u << 20, 5u << 20};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        size_t n = sizes[i];
        unsigned char *p = mm_malloc(n);
        CHECK(p != NULL);
        CHECK(((uintptr_t)p & 15) == 0);               /* выравнивание 16 */
        CHECK(mm_malloc_usable_size(p) >= n);
        fill(p, n, (unsigned char)(n & 0xFF));
        CHECK(check(p, n, (unsigned char)(n & 0xFF)));
        mm_free(p);
    }
}

#define N 20000
static void test_no_overlap(void)
{
    static unsigned char *ptr[N];
    static size_t len[N];
    uint64_t seed = 88172645463325252ull;
    for (int i = 0; i < N; i++) {
        len[i] = rng_next(&seed) % 3000 + 1;
        if (i % 500 == 0) len[i] = 20000 + rng_next(&seed) % 100000;
        ptr[i] = mm_malloc(len[i]);
        CHECK(ptr[i]);
        fill(ptr[i], len[i], (unsigned char)i);
    }
    for (int i = 0; i < N; i++) CHECK(check(ptr[i], len[i], (unsigned char)i));
    for (int i = 0; i < N; i += 2) mm_free(ptr[i]);             /* через один */
    for (int i = 1; i < N; i += 2) CHECK(check(ptr[i], len[i], (unsigned char)i));
    for (int i = 0; i < N; i += 2) {                            /* переиспользование */
        len[i] = rng_next(&seed) % 500 + 1;
        ptr[i] = mm_malloc(len[i]);
        fill(ptr[i], len[i], (unsigned char)(i ^ 0x5A));
    }
    for (int i = 0; i < N; i++)
        CHECK(check(ptr[i], len[i], (unsigned char)((i & 1) ? i : (i ^ 0x5A))));
    for (int i = 0; i < N; i++) mm_free(ptr[i]);
}

static void test_reuse_lifo(void)
{
    void *p = mm_malloc(48);
    mm_free(p);
    void *q = mm_malloc(48);
    CHECK(p == q);                      /* потоковый кэш выдаёт последний освобождённый */
    mm_free(q);
}

static void test_calloc(void)
{
    unsigned char *p = mm_malloc(1000);
    fill(p, 1000, 0xAB);
    mm_free(p);
    unsigned char *c = mm_calloc(1000, 1);
    CHECK(check(c, 1000, 0));           /* память после free должна обнуляться */
    mm_free(c);

    unsigned char *big = mm_malloc(100000);
    fill(big, 100000, 0xCD);
    mm_free(big);                       /* уходит в кэш больших блоков */
    unsigned char *cb = mm_calloc(100000, 1);
    CHECK(check(cb, 100000, 0));
    mm_free(cb);

    errno = 0;
    CHECK(mm_calloc((size_t)-1, 16) == NULL && errno == ENOMEM);   /* переполнение */
}

static void test_realloc(void)
{
    unsigned char *p = mm_realloc(NULL, 10);                       /* = malloc */
    CHECK(p); fill(p, 10, 7);
    size_t n = 10;
    while (n < (4u << 20)) {                                       /* рост */
        size_t m = n * 2;
        p = mm_realloc(p, m);
        CHECK(p);
        CHECK(check(p, n, 7));
        fill(p, m, 7);
        n = m;
    }
    while (n > 8) {                                                /* сжатие */
        n /= 2;
        p = mm_realloc(p, n);
        CHECK(p);
        CHECK(check(p, n, 7));
    }
    CHECK(mm_realloc(p, 0) == NULL);                               /* = free */
}

static void test_aligned(void)
{
    static const size_t sizes[] = {1, 100, 1000, 5000, 9000, 100000};
    for (size_t al = 16; al <= 32768; al <<= 1) {
        for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
            unsigned char *p = mm_memalign(al, sizes[i]);
            CHECK(p);
            CHECK(((uintptr_t)p & (al - 1)) == 0);
            CHECK(mm_malloc_usable_size(p) >= sizes[i]);
            fill(p, sizes[i], 0x11);
            mm_free(p);
        }
    }
    CHECK(mm_memalign(65536, 10) == NULL);                         /* ограничение */
    void *r = NULL;
    CHECK(mm_posix_memalign(&r, 3, 10) == EINVAL);
    CHECK(mm_posix_memalign(&r, 64, 10) == 0 && ((uintptr_t)r & 63) == 0);
    mm_free(r);
}

static void test_churn(void)
{
    /* Массовые malloc/free: проходим refill, flush и возврат span-ов в ОС. */
    mm_stats_t before, after;
    mm_get_stats(&before);
    static void *keep[50000];
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 50000; i++) { keep[i] = mm_malloc(16 + (i % 7) * 40); CHECK(keep[i]); }
        for (int i = 0; i < 50000; i++) mm_free(keep[i]);
    }
    mm_get_stats(&after);
    CHECK(after.refills > before.refills);
    CHECK(after.flushes > before.flushes);
    CHECK(after.spans_released > before.spans_released);           /* munmap произошёл */
}

int main(void)
{
    test_sizes();      puts("sizes ok");
    test_no_overlap(); puts("no_overlap ok");
    test_reuse_lifo(); puts("reuse ok");
    test_calloc();     puts("calloc ok");
    test_realloc();    puts("realloc ok");
    test_aligned();    puts("aligned ok");
    test_churn();      puts("churn ok");
    return 0;
}
