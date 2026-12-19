/* Эталонная реализация поиска первого установленного бита на C. */
#include "mm_asm.h"

long mm_bitmap_find_first_set_c(const uint64_t *bm, size_t nwords)
{
    for (size_t i = 0; i < nwords; i++) {
        if (bm[i])
            return (long)(i * 64 + (size_t)__builtin_ctzll(bm[i]));
    }
    return -1;
}
