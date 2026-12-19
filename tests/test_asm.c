/* Проверка ассемблерных функций против эталонных реализаций на C / memcpy. */
#include "mm_asm.h"
#include "test_util.h"
#include <string.h>

static void test_ffs(void)
{
    uint64_t bm[63];
    uint64_t seed = 1234567;

    for (size_t n = 0; n <= 63; n++) {                         /* всё нули */
        memset(bm, 0, sizeof bm);
        CHECK(mm_bitmap_find_first_set(bm, n) == -1);
    }
    for (size_t n = 1; n <= 63; n++)                           /* один бит в каждой позиции */
        for (size_t bit = 0; bit < n * 64; bit++) {
            memset(bm, 0, sizeof bm);
            bm[bit / 64] = 1ull << (bit % 64);
            CHECK(mm_bitmap_find_first_set(bm, n) == (long)bit);
        }
    for (int iter = 0; iter < 200000; iter++) {                /* случайные карты */
        size_t n = 1 + rng_next(&seed) % 63;
        for (size_t i = 0; i < n; i++) {
            uint64_t r = rng_next(&seed);
            bm[i] = (r % 5 == 0) ? (rng_next(&seed) & rng_next(&seed) & rng_next(&seed)) : 0;
        }
        CHECK(mm_bitmap_find_first_set(bm, n) == mm_bitmap_find_first_set_c(bm, n));
    }
}

static void test_copy(void)
{
    enum { MAXN = 5000 };
    static unsigned char src[MAXN + 64], dst[MAXN + 64], ref[MAXN + 64];
    uint64_t seed = 42;
    for (size_t i = 0; i < sizeof src; i++) src[i] = (unsigned char)rng_next(&seed);

    for (size_t n = 0; n <= MAXN; n += (n < 600 ? 1 : 37)) {
        for (size_t so = 0; so < 3; so++) for (size_t d_o = 0; d_o < 3; d_o++) {
            memset(dst, 0xEE, sizeof dst);
            memset(ref, 0xEE, sizeof ref);
            void *r = mm_copy_asm(dst + d_o, src + so, n);
            memcpy(ref + d_o, src + so, n);
            CHECK(r == dst + d_o);
            CHECK(memcmp(dst, ref, sizeof dst) == 0);          /* и соседние байты не тронуты */
        }
    }
}

int main(void)
{
    test_ffs();  puts("asm ffs ok");
    test_copy(); puts("asm copy ok");
    return 0;
}
