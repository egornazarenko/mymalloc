/* Микробенчмарк: ассемблерные функции против версий на C (поиск бита, копирование). */
#include "mm_asm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static void bench_ffs(size_t bit_pos, const char *label)
{
    uint64_t bm[63]; memset(bm, 0, sizeof bm);
    bm[bit_pos / 64] = 1ull << (bit_pos % 64);
    const long N = 20000000; volatile long sink = 0;
    double t0 = now(); for (long i = 0; i < N; i++) sink += mm_bitmap_find_first_set_c(bm, 63);
    double c = now() - t0;
    t0 = now();        for (long i = 0; i < N; i++) sink += mm_bitmap_find_first_set(bm, 63);
    double a = now() - t0;
    printf("ffs,%s,%.2f,%.2f,%.2f\n", label, c / N * 1e9, a / N * 1e9, c / a);
    (void)sink;
}

static void bench_copy(size_t n)
{
    unsigned char *s = malloc(n + 64), *d = malloc(n + 64);
    memset(s, 1, n + 64);
    long N = (long)(400000000 / (n + 64)); if (N < 1000) N = 1000;
    double t0 = now(); for (long i = 0; i < N; i++) { memcpy(d, s, n); __asm__ volatile("" ::: "memory"); }
    double m = now() - t0;
    t0 = now();        for (long i = 0; i < N; i++) { mm_copy_asm(d, s, n); __asm__ volatile("" ::: "memory"); }
    double a = now() - t0;
    printf("copy,%zu B,%.2f,%.2f,%.2f\n", n, m / N * 1e9, a / N * 1e9, m / a);
    free(s); free(d);
}

int main(void)
{
    puts("# test,case,C_or_memcpy_ns,asm_ns,speedup(C/asm)");
    bench_ffs(0, "бит в слове 0");
    bench_ffs(20 * 64 + 5, "бит в слове 20");
    bench_ffs(62 * 64 + 63, "бит в слове 62 (худший случай)");
    size_t sizes[] = {16, 64, 200, 1024, 4096, 65536};
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) bench_copy(sizes[i]);
    return 0;
}
