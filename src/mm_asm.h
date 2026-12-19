/*
 * mm_asm.h - функции ассемблерного модуля (src/asm/mm_asm.asm) и их
 * эталонные реализации на C (src/mm_bitmap_c.c). Эталоны нужны для
 * тестов корректности и для сравнения скорости C и ассемблера.
 */
#ifndef MM_ASM_H
#define MM_ASM_H

#include <stddef.h>
#include <stdint.h>

/* Индекс (от 0) младшего установленного бита в массиве из nwords 64-битных
 * слов или -1, если все биты нулевые. */
long mm_bitmap_find_first_set(const uint64_t *bm, size_t nwords);     /* NASM */
long mm_bitmap_find_first_set_c(const uint64_t *bm, size_t nwords);   /* C    */

/* Копирование n байт (области не пересекаются). Возвращает dst. */
void *mm_copy_asm(void *dst, const void *src, size_t n);              /* NASM */

#endif
