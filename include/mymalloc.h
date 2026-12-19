/*
 * mymalloc.h - публичный интерфейс учебного аллокатора памяти.
 *
 * Функции с префиксом mm_ можно вызывать напрямую (тесты, бенчмарки).
 * Для подмены системного malloc используется libmymalloc.so + LD_PRELOAD
 * (см. src/preload.c), там те же функции экспортируются под стандартными именами.
 */
#ifndef MYMALLOC_H
#define MYMALLOC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void  *mm_malloc(size_t size);
void   mm_free(void *ptr);
void  *mm_calloc(size_t nmemb, size_t size);
void  *mm_realloc(void *ptr, size_t size);
void  *mm_memalign(size_t alignment, size_t size);
int    mm_posix_memalign(void **out, size_t alignment, size_t size);
size_t mm_malloc_usable_size(void *ptr);

/* Счётчики для диагностики и отчёта (обновляются только на медленных путях). */
typedef struct {
    uint64_t spans_created;    /* сколько span-ов выделено у ОС                */
    uint64_t spans_released;   /* сколько span-ов возвращено ОС (munmap)       */
    uint64_t refills;          /* обращений потокового кэша к центральной куче */
    uint64_t flushes;          /* сбросов потокового кэша в центральную кучу   */
    uint64_t large_allocs;     /* выделений больше MM_MAX_SMALL                */
    uint64_t large_cache_hits; /* из них удовлетворено кэшем больших блоков    */
    uint64_t mapped_bytes;     /* сейчас отображено у ОС (span-ы + большие)    */
} mm_stats_t;

void mm_get_stats(mm_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif /* MYMALLOC_H */
