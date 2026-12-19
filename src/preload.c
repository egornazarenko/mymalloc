/*
 * preload.c - экспорт аллокатора под стандартными именами libc.
 *
 * Собирается в libmymalloc.so. Запуск любой программы с нашим аллокатором:
 *     LD_PRELOAD=./build/libmymalloc.so ls -R /usr
 * Динамический компоновщик находит malloc/free именно здесь раньше, чем в libc,
 * поэтому все вызовы программы и самой libc (strdup, fopen, ...) идут к нам.
 */
#define _GNU_SOURCE
#include "mymalloc.h"
#include <errno.h>
#include <stdint.h>

#define EXPORT __attribute__((visibility("default")))

EXPORT void *malloc(size_t n)                      { return mm_malloc(n); }
EXPORT void  free(void *p)                         { mm_free(p); }
EXPORT void *calloc(size_t a, size_t b)            { return mm_calloc(a, b); }
EXPORT void *realloc(void *p, size_t n)            { return mm_realloc(p, n); }
EXPORT void *memalign(size_t al, size_t n)         { return mm_memalign(al, n); }
EXPORT void *aligned_alloc(size_t al, size_t n)    { return mm_memalign(al, n); }
EXPORT int   posix_memalign(void **r, size_t al, size_t n) { return mm_posix_memalign(r, al, n); }
EXPORT void *valloc(size_t n)                      { return mm_memalign(4096, n); }
EXPORT void *pvalloc(size_t n)                     { return mm_memalign(4096, (n + 4095) & ~(size_t)4095); }
EXPORT size_t malloc_usable_size(void *p)          { return mm_malloc_usable_size(p); }

EXPORT void *reallocarray(void *p, size_t a, size_t b)
{
    size_t t;
    if (__builtin_mul_overflow(a, b, &t)) { errno = ENOMEM; return NULL; }
    return mm_realloc(p, t);
}
