/*
 * mm_core.c - ядро аллокатора памяти общего назначения.
 *
 * Архитектура (подробно в docs/ARCHITECTURE.md):
 *
 *   malloc(n)
 *     |-- n <= 8 KiB: "малый" путь
 *     |     потоковый кэш (tcache) -> центральная куча класса -> span -> mmap
 *     `-- n  > 8 KiB: "большой" путь: отдельное отображение mmap (+ кэш)
 *
 *  span      - 64 KiB, выровнен по 64 KiB. Разбит на блоки одного размера.
 *              В начале (1 KiB) лежит заголовок с битовой картой свободных
 *              блоков. Адрес заголовка по указателю: ptr & ~(64KiB - 1).
 *  tcache    - у каждого потока по односвязному списку свободных блоков на
 *              каждый size-класс. Быстрый путь без блокировок.
 *  central   - у каждого size-класса: мьютекс + список span-ов со свободными
 *              блоками. Потоки берут/возвращают блоки пачками.
 */
#define _GNU_SOURCE
#include "mymalloc.h"
#include "mm_asm.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MM_USE_ASM
#define MM_USE_ASM 1
#endif

/* Ассемблер используется для поиска свободного блока в битовой карте.
 * mm_copy_asm в аллокаторе НЕ используется: замеры (bench/bench_asm.c) показали,
 * что на малых размерах memcpy из glibc быстрее. См. docs/BENCHMARKS.md. */
#if MM_USE_ASM
#define FIND_FIRST_SET mm_bitmap_find_first_set
#else
#define FIND_FIRST_SET mm_bitmap_find_first_set_c
#endif

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

/* Константы                                                          */
#define SPAN_SIZE      65536u            /* размер и выравнивание span-а      */
#define HDR_SIZE       1024u             /* место под заголовок в начале span */
#define MAX_SMALL      8192u             /* максимум для "малого" пути        */
#define NCLASSES       32u               /* число size-классов                */
#define BITMAP_WORDS   63u               /* (SPAN-HDR)/16 блоков / 64 бита    */
#define CHUNK_SPANS    16u               /* span-ов за один mmap              */
#define EMPTY_KEEP     2u                /* пустых span-ов держим на класс    */
#define PAGE           4096u
#define MAGIC_SMALL    0x4D4D5350u       /* "MMSP" */
#define MAGIC_LARGE    0x4D4D4C47u       /* "MMLG" */

#define LCACHE_N        16u              /* записей в кэше больших блоков     */
#define LCACHE_MAX_LEN  (4u << 20)       /* кэшируем блоки не больше 4 MiB    */
#define LCACHE_MAX_BYTES (16u << 20)     /* и не больше 16 MiB суммарно       */

#define MIN_BATCH 4u
#define MAX_BATCH 64u

/* Размеры классов: 16..128 шаг 16, дальше по 4 шага на каждую степень двойки. */
static const uint32_t class_size[NCLASSES] = {
    16, 32, 48, 64, 80, 96, 112, 128,
    160, 192, 224, 256,
    320, 384, 448, 512,
    640, 768, 896, 1024,
    1280, 1536, 1792, 2048,
    2560, 3072, 3584, 4096,
    5120, 6144, 7168, 8192,
};

/* Структуры данных                                                   */
/* Свободный блок хранит указатель на следующий прямо в себе. */
typedef struct block { struct block *next; } block_t;

/* Заголовок "малого" span-а. Лежит в первых байтах span-а. */
typedef struct span {
    uint32_t magic;          /* MAGIC_SMALL (ДОЛЖНО быть первым полем)        */
    uint32_t cls;            /* номер size-класса                             */
    uint32_t block_size;
    uint32_t nblocks;
    uint32_t nfree;          /* блоков с битом 1 в карте (не выданных никому) */
    uint32_t hint;           /* все слова карты левее hint - нулевые          */
    uint32_t in_list;        /* лежит ли span в списке класса                 */
    uint32_t pad;
    struct span *next, *prev;
    uint64_t bitmap[BITMAP_WORDS];   /* 1 = блок свободен в span-е            */
} span_t;

/* Заголовок "большого" блока. Тоже в начале span-выровненного адреса. */
typedef struct large_hdr {
    uint32_t magic;          /* MAGIC_LARGE (ДОЛЖНО быть первым полем)        */
    uint32_t pad;
    size_t   map_len;        /* длина отображения, начиная с заголовка        */
    size_t   offset;         /* пользовательский адрес = base + offset        */
} large_hdr_t;

_Static_assert(sizeof(span_t) <= HDR_SIZE, "span header too large");
_Static_assert(sizeof(large_hdr_t) <= HDR_SIZE, "large header too large");
_Static_assert((SPAN_SIZE - HDR_SIZE) / 16 / 64 == BITMAP_WORDS, "bitmap size");

/* Центральная куча одного size-класса. Выравнивание - против false sharing. */
typedef struct {
    pthread_mutex_t lock;
    span_t *head;            /* span-ы, где есть свободные блоки              */
    uint32_t nempty;         /* сколько из них полностью свободны             */
} __attribute__((aligned(64))) central_t;

static central_t central[NCLASSES];

/* Потоковый кэш. */
typedef struct { block_t *head; uint32_t count; } bin_t;
typedef struct { bin_t bins[NCLASSES]; int inited; } tcache_t;

static __thread tcache_t tcache __attribute__((tls_model("initial-exec")));

static uint8_t  size_to_class[MAX_SMALL / 16 + 1];
static uint32_t batch_of[NCLASSES];
static uint32_t limit_of[NCLASSES];

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_key_t  tc_key;

/* Источник span-ов: "кусок" адресного пространства, нарезаемый по 64 KiB. */
static pthread_mutex_t chunk_lock;
static uintptr_t chunk_cur, chunk_end;

/* Кэш больших блоков. */
typedef struct { void *base; size_t len; } lc_entry_t;
static pthread_mutex_t lcache_lock;
static lc_entry_t lcache[LCACHE_N];
static size_t lcache_bytes;

/* Статистика. */
static _Atomic uint64_t st_spans_created, st_spans_released, st_refills,
    st_flushes, st_large_allocs, st_large_hits, st_mapped;

/* Служебное                                                          */
static void mm_die(const char *msg)
{
    /* Без malloc/printf: пишем напрямую в stderr. */
    static const char pre[] = "mymalloc: fatal: ";
    ssize_t r = write(2, pre, sizeof pre - 1);
    r += write(2, msg, strlen(msg));
    r += write(2, "\n", 1);
    (void)r;
    abort();
}

static inline span_t *span_of(const void *p)
{
    return (span_t *)((uintptr_t)p & ~(uintptr_t)(SPAN_SIZE - 1));
}

static inline size_t round_up(size_t x, size_t a) { return (x + a - 1) & ~(a - 1); }

/* Инициализация                                                      */
static void tcache_destroy(void *arg);

static void global_init(void)
{
    unsigned c = 0;
    for (unsigned i = 0; i <= MAX_SMALL / 16; i++) {
        unsigned sz = i * 16;
        while (class_size[c] < sz) c++;
        size_to_class[i] = (uint8_t)c;
    }
    for (unsigned k = 0; k < NCLASSES; k++) {
        unsigned b = 16384u / class_size[k];
        if (b < MIN_BATCH) b = MIN_BATCH;
        if (b > MAX_BATCH) b = MAX_BATCH;
        batch_of[k] = b;
        limit_of[k] = 2 * b;
    }
    pthread_key_create(&tc_key, tcache_destroy);
}

static void tcache_init(tcache_t *tc)
{
    pthread_once(&g_once, global_init);
    tc->inited = 1;                      /* до setspecific: он может звать malloc */
    pthread_setspecific(tc_key, tc);     /* чтобы получить вызов при выходе потока */
}

static inline tcache_t *get_tcache(void)
{
    tcache_t *tc = &tcache;
    if (UNLIKELY(!tc->inited)) tcache_init(tc);
    return tc;
}

/* Получение span-ов у ОС*/
static void *span_alloc(void)
{
    pthread_mutex_lock(&chunk_lock);
    if (chunk_cur == chunk_end) {
        size_t chunk = (size_t)CHUNK_SPANS * SPAN_SIZE;
        size_t len = chunk + SPAN_SIZE;          /* запас для выравнивания */
        void *m = mmap(NULL, len, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) {
            pthread_mutex_unlock(&chunk_lock);
            return NULL;
        }
        uintptr_t a = round_up((uintptr_t)m, SPAN_SIZE);
        if (a > (uintptr_t)m) munmap(m, a - (uintptr_t)m);
        uintptr_t tail = a + chunk, end = (uintptr_t)m + len;
        if (end > tail) munmap((void *)tail, end - tail);
        chunk_cur = a;
        chunk_end = a + chunk;
    }
    void *p = (void *)chunk_cur;
    chunk_cur += SPAN_SIZE;
    pthread_mutex_unlock(&chunk_lock);
    return p;
}

/* Списки span-ов (вызывать под блокировкой класса)*/
static void list_push(central_t *c, span_t *sp)
{
    sp->prev = NULL;
    sp->next = c->head;
    if (c->head) c->head->prev = sp;
    c->head = sp;
    sp->in_list = 1;
}

static void list_remove(central_t *c, span_t *sp)
{
    if (sp->prev) sp->prev->next = sp->next; else c->head = sp->next;
    if (sp->next) sp->next->prev = sp->prev;
    sp->next = sp->prev = NULL;
    sp->in_list = 0;
}

static span_t *span_new(unsigned cls)
{
    span_t *sp = span_alloc();           /* свежая память от mmap - нули */
    if (!sp) return NULL;
    sp->magic = MAGIC_SMALL;
    sp->cls = cls;
    sp->block_size = class_size[cls];
    sp->nblocks = (SPAN_SIZE - HDR_SIZE) / sp->block_size;
    sp->nfree = sp->nblocks;
    for (unsigned i = 0; i < sp->nblocks / 64; i++)
        sp->bitmap[i] = ~0ull;
    if (sp->nblocks % 64)
        sp->bitmap[sp->nblocks / 64] = (1ull << (sp->nblocks % 64)) - 1;
#ifdef MM_DEBUG
    memset((char *)sp + HDR_SIZE, 0xDD, SPAN_SIZE - HDR_SIZE);
#endif
    atomic_fetch_add_explicit(&st_spans_created, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&st_mapped, SPAN_SIZE, memory_order_relaxed);
    return sp;
}

/* Забрать до want блоков из span-а в список *out. Под блокировкой класса. */
static unsigned span_take(span_t *sp, unsigned want, block_t **out)
{
    unsigned got = 0;
    while (got < want && sp->nfree) {
        size_t w = sp->hint;
        long r = FIND_FIRST_SET(sp->bitmap + w, BITMAP_WORDS - w);
        if (UNLIKELY(r < 0)) mm_die("internal error: bitmap/nfree mismatch");
        size_t idx = (size_t)r + w * 64;
        sp->bitmap[idx >> 6] &= ~(1ull << (idx & 63));
        sp->hint = (uint32_t)(idx >> 6);
        sp->nfree--;
        block_t *b = (block_t *)((char *)sp + HDR_SIZE + idx * sp->block_size);
        b->next = *out;
        *out = b;
        got++;
    }
    return got;
}

/* Центральная куча: выдать пачку / принять пачку*/
static block_t *central_acquire(unsigned cls, unsigned want, unsigned *got_out)
{
    central_t *c = &central[cls];
    block_t *head = NULL;
    unsigned got = 0;

    pthread_mutex_lock(&c->lock);
    while (got < want) {
        span_t *sp = c->head;
        if (!sp) {
            sp = span_new(cls);
            if (!sp) break;
            list_push(c, sp);
            c->nempty++;
        }
        if (sp->nfree == sp->nblocks) c->nempty--;   /* перестанет быть пустым */
        got += span_take(sp, want - got, &head);
        if (sp->nfree == 0) list_remove(c, sp);       /* полный - из списка вон */
    }
    pthread_mutex_unlock(&c->lock);
    *got_out = got;
    return head;
}

static void central_release(unsigned cls, block_t *list)
{
    central_t *c = &central[cls];

    pthread_mutex_lock(&c->lock);
    while (list) {
        block_t *b = list;
        list = b->next;                      /* читаем ДО того, как вернём блок */
        span_t *sp = span_of(b);
        size_t idx = ((char *)b - (char *)sp - HDR_SIZE) / sp->block_size;
        uint64_t mask = 1ull << (idx & 63);

        if (UNLIKELY(sp->magic != MAGIC_SMALL || idx >= sp->nblocks)) {
            pthread_mutex_unlock(&c->lock);
            mm_die("corrupted free list");
        }
        if (UNLIKELY(sp->bitmap[idx >> 6] & mask)) {
            pthread_mutex_unlock(&c->lock);
            mm_die("double free detected");
        }
        sp->bitmap[idx >> 6] |= mask;
        if ((uint32_t)(idx >> 6) < sp->hint) sp->hint = (uint32_t)(idx >> 6);

        int was_full = (sp->nfree == 0);
        sp->nfree++;
        if (was_full) list_push(c, sp);

        if (sp->nfree == sp->nblocks) {              /* span стал пустым */
            if (c->nempty >= EMPTY_KEEP) {
                list_remove(c, sp);
                munmap(sp, SPAN_SIZE);               /* вернуть память ОС */
                atomic_fetch_add_explicit(&st_spans_released, 1, memory_order_relaxed);
                atomic_fetch_sub_explicit(&st_mapped, SPAN_SIZE, memory_order_relaxed);
            } else {
                c->nempty++;
            }
        }
    }
    pthread_mutex_unlock(&c->lock);
}

/* Потоковый кэш: refill / flush*/
static void *alloc_slow(tcache_t *tc, unsigned cls)
{
    unsigned got = 0;
    block_t *list = central_acquire(cls, batch_of[cls], &got);
    atomic_fetch_add_explicit(&st_refills, 1, memory_order_relaxed);
    if (!list) { errno = ENOMEM; return NULL; }
    bin_t *bin = &tc->bins[cls];
    bin->head = list->next;
    bin->count = got - 1;
    return list;
}

/* Оставить в корзине keep блоков, остальное вернуть в центральную кучу. */
static void bin_flush(bin_t *bin, unsigned cls, uint32_t keep)
{
    if (bin->count <= keep) return;
    block_t *rel;
    if (keep == 0) {
        rel = bin->head;
        bin->head = NULL;
    } else {
        block_t *last = bin->head;
        for (uint32_t i = 1; i < keep; i++) last = last->next;
        rel = last->next;
        last->next = NULL;
    }
    bin->count = keep;
    atomic_fetch_add_explicit(&st_flushes, 1, memory_order_relaxed);
    central_release(cls, rel);
}

/* Вызывается при завершении потока: вернуть всё в центральную кучу. */
static void tcache_destroy(void *arg)
{
    tcache_t *tc = arg;
    for (unsigned k = 0; k < NCLASSES; k++)
        bin_flush(&tc->bins[k], k, 0);
    tc->inited = 0;
}

/* Большие блоки (> MAX_SMALL)*/
static void *large_alloc(size_t size, size_t align, int *fresh)
{
    size_t offset = align > HDR_SIZE ? align : HDR_SIZE;
    if (size > (size_t)PTRDIFF_MAX - offset - 2 * SPAN_SIZE) {
        errno = ENOMEM;
        return NULL;
    }
    size_t len = round_up(offset + size, PAGE);

    /* 1. Попробовать кэш: подходит блок, если не сильно больше нужного. */
    if (len <= LCACHE_MAX_LEN) {
        pthread_mutex_lock(&lcache_lock);
        for (unsigned i = 0; i < LCACHE_N; i++) {
            lc_entry_t *e = &lcache[i];
            if (e->base && e->len >= len && e->len - len <= len / 4 + PAGE &&
                ((large_hdr_t *)e->base)->offset == offset) {
                void *base = e->base;
                lcache_bytes -= e->len;
                e->base = NULL;
                pthread_mutex_unlock(&lcache_lock);
                atomic_fetch_add_explicit(&st_large_allocs, 1, memory_order_relaxed);
                atomic_fetch_add_explicit(&st_large_hits, 1, memory_order_relaxed);
                if (fresh) *fresh = 0;
                return (char *)base + offset;
            }
        }
        pthread_mutex_unlock(&lcache_lock);
    }

    /* 2. mmap с запасом и подрезка до адреса, кратного SPAN_SIZE. */
    size_t total = len + SPAN_SIZE;
    void *m = mmap(NULL, total, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) { errno = ENOMEM; return NULL; }
    uintptr_t a = round_up((uintptr_t)m, SPAN_SIZE);
    if (a > (uintptr_t)m) munmap(m, a - (uintptr_t)m);
    uintptr_t tail = a + len, end = (uintptr_t)m + total;
    if (end > tail) munmap((void *)tail, end - tail);

    large_hdr_t *h = (large_hdr_t *)a;
    h->magic = MAGIC_LARGE;
    h->map_len = len;
    h->offset = offset;
    atomic_fetch_add_explicit(&st_large_allocs, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&st_mapped, len, memory_order_relaxed);
    if (fresh) *fresh = 1;
    return (char *)a + offset;
}

static void large_free(large_hdr_t *h)
{
    size_t len = h->map_len;
    if (len <= LCACHE_MAX_LEN) {
        pthread_mutex_lock(&lcache_lock);
        if (lcache_bytes + len <= LCACHE_MAX_BYTES) {
            for (unsigned i = 0; i < LCACHE_N; i++) {
                if (!lcache[i].base) {
                    lcache[i].base = h;
                    lcache[i].len = len;
                    lcache_bytes += len;
                    pthread_mutex_unlock(&lcache_lock);
                    return;
                }
            }
        }
        pthread_mutex_unlock(&lcache_lock);
    }
    munmap(h, len);
    atomic_fetch_sub_explicit(&st_mapped, len, memory_order_relaxed);
}

/* Публичный интерфейс*/
void *mm_malloc(size_t n)
{
    if (LIKELY(n <= MAX_SMALL)) {
        tcache_t *tc = get_tcache();
        unsigned cls = size_to_class[(n + 15) >> 4];
        bin_t *bin = &tc->bins[cls];
        block_t *b = bin->head;
        if (LIKELY(b != NULL)) {
            bin->head = b->next;
            bin->count--;
#ifdef MM_DEBUG
            for (size_t i = sizeof(block_t); i < class_size[cls]; i++)
                if (((unsigned char *)b)[i] != 0xDD)
                    mm_die("use-after-free: freed block was modified");
#endif
            return b;
        }
        return alloc_slow(tc, cls);
    }
    return large_alloc(n, 16, NULL);
}

void mm_free(void *p)
{
    if (!p) return;
    span_t *sp = span_of(p);

    if (LIKELY(sp->magic == MAGIC_SMALL)) {
        tcache_t *tc = get_tcache();
        unsigned cls = sp->cls;
        bin_t *bin = &tc->bins[cls];
        block_t *b = p;
        if (UNLIKELY(bin->head == b)) mm_die("double free detected");
#ifdef MM_DEBUG
        if (((char *)p - (char *)sp - HDR_SIZE) % sp->block_size)
            mm_die("invalid pointer: not the start of a block");
        for (block_t *q = bin->head; q; q = q->next)
            if (q == b) mm_die("double free detected (thread cache)");
        memset((char *)b + sizeof(block_t), 0xDD, sp->block_size - sizeof(block_t));
#endif
        b->next = bin->head;
        bin->head = b;
        bin->count++;
        if (UNLIKELY(bin->count > limit_of[cls]))
            bin_flush(bin, cls, limit_of[cls] / 2);
        return;
    }
    if (sp->magic == MAGIC_LARGE) {
        large_free((large_hdr_t *)sp);
        return;
    }
    mm_die("invalid pointer passed to free");
}

size_t mm_malloc_usable_size(void *p)
{
    if (!p) return 0;
    span_t *sp = span_of(p);
    if (sp->magic == MAGIC_SMALL) return sp->block_size;
    if (sp->magic == MAGIC_LARGE) {
        large_hdr_t *h = (large_hdr_t *)sp;
        return h->map_len - (size_t)((char *)p - (char *)h);
    }
    mm_die("invalid pointer passed to malloc_usable_size");
    return 0;
}

void *mm_calloc(size_t nmemb, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(nmemb, size, &total)) { errno = ENOMEM; return NULL; }
    void *p;
    int fresh = 0;
    if (total > MAX_SMALL) p = large_alloc(total, 16, &fresh);
    else p = mm_malloc(total);
    if (!p) return NULL;
#ifdef MM_DEBUG
    fresh = 0;                       /* в отладочной сборке память забита 0xDD */
#endif
    if (!fresh) memset(p, 0, total); /* свежий mmap уже нулевой */
    return p;
}

void *mm_realloc(void *p, size_t size)
{
    if (!p) return mm_malloc(size);
    if (size == 0) { mm_free(p); return NULL; }
    size_t usable = mm_malloc_usable_size(p);
    /* Помещается и не слишком расточительно - оставляем на месте. */
    if (size <= usable && (size >= usable / 2 || usable <= 64)) return p;
    void *q = mm_malloc(size);
    if (!q) return NULL;
    memcpy(q, p, size < usable ? size : usable);
    mm_free(p);
    return q;
}

void *mm_memalign(size_t align, size_t size)
{
    if (align == 0 || (align & (align - 1))) { errno = EINVAL; return NULL; }
    if (align <= 16) return mm_malloc(size);
    if (align >= SPAN_SIZE) { errno = ENOMEM; return NULL; }   /* ограничение */

    if (align <= 1024 && size <= MAX_SMALL) {
        /* Блоки степени двойки выровнены по min(размер, 1024). */
        size_t n = size < align ? align : size;
        size_t p2 = 16;
        while (p2 < n) p2 <<= 1;
        if (p2 <= MAX_SMALL) return mm_malloc(p2);
    }
    return large_alloc(size, align, NULL);
}

int mm_posix_memalign(void **out, size_t align, size_t size)
{
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    int saved = errno;
    void *p = mm_memalign(align, size);
    if (!p) { int e = errno ? errno : ENOMEM; errno = saved; return e; }
    *out = p;
    return 0;
}

void mm_get_stats(mm_stats_t *s)
{
    s->spans_created    = atomic_load(&st_spans_created);
    s->spans_released   = atomic_load(&st_spans_released);
    s->refills          = atomic_load(&st_refills);
    s->flushes          = atomic_load(&st_flushes);
    s->large_allocs     = atomic_load(&st_large_allocs);
    s->large_cache_hits = atomic_load(&st_large_hits);
    s->mapped_bytes     = atomic_load(&st_mapped);
}

/* При MM_STATS=1 печатаем статистику при завершении процесса. */
__attribute__((destructor)) static void mm_report(void)
{
    const char *e = getenv("MM_STATS");
    if (!e || e[0] != '1') return;
    mm_stats_t s;
    mm_get_stats(&s);
    char buf[256];
    int n = 0;
    /* snprintf может звать malloc в некоторых libc, но здесь он вызывается
     * в конце работы и использует стековый буфер. */
    n = snprintf(buf, sizeof buf,
        "mymalloc: spans +%lu/-%lu, refills %lu, flushes %lu, large %lu (cache hits %lu), mapped %lu KiB\n",
        (unsigned long)s.spans_created, (unsigned long)s.spans_released,
        (unsigned long)s.refills, (unsigned long)s.flushes,
        (unsigned long)s.large_allocs, (unsigned long)s.large_cache_hits,
        (unsigned long)(s.mapped_bytes >> 10));
    if (n > 0) { ssize_t r = write(2, buf, (size_t)n); (void)r; }
}
