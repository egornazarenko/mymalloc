; mm_asm.asm - ассемблерный модуль аллокатора (NASM, x86-64, System V ABI).
;
; Собирается:  nasm -f elf64 -g -F dwarf mm_asm.asm
;
; System V ABI (Linux x86-64):
;   аргументы целые/указатели: rdi, rsi, rdx, rcx, r8, r9
;   результат: rax
;   можно свободно менять: rax, rcx, rdx, rsi, rdi, r8-r11 (caller-saved)
;   нельзя портить без восстановления: rbx, rbp, r12-r15
;   флаг направления DF на входе всегда 0

default rel
section .text

global mm_bitmap_find_first_set
global mm_copy_asm

; long mm_bitmap_find_first_set(const uint64_t *bm, size_t nwords)
;   rdi = bm, rsi = nwords
;   Возвращает индекс младшего установленного бита или -1.
;
; Идея: сначала пропускаем «пустые» участки по 4 слова за итерацию
; (OR четырёх слов == 0 => во всех 256 битах нет единиц), затем ищем
; точное слово по одному и берём в нём младший бит командой BSF.
mm_bitmap_find_first_set:
    xor     ecx, ecx                    ; rcx = индекс слова
.skip4:
    lea     rax, [rcx + 4]
    cmp     rax, rsi
    ja      .loop1                      ; осталось < 4 слов -> по одному
    mov     rdx, [rdi + rcx*8]
    or      rdx, [rdi + rcx*8 + 8]
    or      rdx, [rdi + rcx*8 + 16]
    or      rdx, [rdi + rcx*8 + 24]
    jnz     .loop1                      ; где-то в этих 4 словах есть бит
    mov     rcx, rax                    ; пропускаем 4 слова
    jmp     .skip4

.loop1:
    cmp     rcx, rsi
    jae     .none
    mov     rdx, [rdi + rcx*8]
    test    rdx, rdx
    jnz     .found
    inc     rcx
    jmp     .loop1

.found:
    bsf     rdx, rdx                    ; rdx = номер младшего единичного бита
    mov     rax, rcx
    shl     rax, 6                      ; rax = rcx * 64
    add     rax, rdx
    ret

.none:
    mov     rax, -1
    ret

; void *mm_copy_asm(void *dst, const void *src, size_t n)
;   rdi = dst, rsi = src, rdx = n.  Области не пересекаются.
;   Малые размеры: цикл по 8 байт + хвост. Большие (>= 256): rep movsb
;   (на современных процессорах с ERMS это быстрый микрокод).
mm_copy_asm:
    mov     rax, rdi                    ; результат = dst
    cmp     rdx, 256
    jae     .big
    mov     rcx, rdx
    shr     rcx, 3                      ; rcx = n / 8
    jz      .tail
.q:
    mov     r8, [rsi]
    mov     [rdi], r8
    add     rsi, 8
    add     rdi, 8
    dec     rcx
    jnz     .q
.tail:
    mov     rcx, rdx
    and     rcx, 7                      ; rcx = n % 8
    rep movsb
    ret
.big:
    mov     rcx, rdx
    rep movsb
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
