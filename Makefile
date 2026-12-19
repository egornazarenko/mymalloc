# Сборка проекта mymalloc.   make help - список целей.
CC      ?= gcc
NASM    ?= nasm
CSTD    := -std=gnu17
WARN    := -Wall -Wextra
OPT     := -O2 -g
CFLAGS  := $(CSTD) $(WARN) $(OPT) -fPIC -pthread -Iinclude -Isrc
LDFLAGS := -pthread

B := build
.DEFAULT_GOAL := all

CORE_SRC := src/mm_core.c src/mm_bitmap_c.c

# Ядро собирается в нескольких вариантах:
#   rel   - обычная сборка с ассемблерным модулем
#   noasm - то же, но на чистом C (для сравнения скорости)
#   dbg   - отладочная: яд 0xDD, проверка use-after-free и double free
$(B)/rel/%.o:   src/%.c      ; @mkdir -p $(@D); $(CC) $(CFLAGS) -DMM_USE_ASM=1 -c $< -o $@
$(B)/noasm/%.o: src/%.c      ; @mkdir -p $(@D); $(CC) $(CFLAGS) -DMM_USE_ASM=0 -c $< -o $@
$(B)/dbg/%.o:   src/%.c      ; @mkdir -p $(@D); $(CC) $(CFLAGS) -DMM_USE_ASM=1 -DMM_DEBUG -c $< -o $@
$(B)/asm.o: src/asm/mm_asm.asm ; @mkdir -p $(@D); $(NASM) -f elf64 -g -F dwarf $< -o $@
$(B)/preload_%.o: src/preload.c ; @mkdir -p $(@D); $(CC) $(CFLAGS) -fno-builtin -c $< -o $@

OBJ_REL   := $(B)/rel/mm_core.o   $(B)/rel/mm_bitmap_c.o   $(B)/asm.o
OBJ_NOASM := $(B)/noasm/mm_core.o $(B)/noasm/mm_bitmap_c.o $(B)/asm.o
OBJ_DBG   := $(B)/dbg/mm_core.o   $(B)/dbg/mm_bitmap_c.o   $(B)/asm.o

all: $(B)/libmymalloc.so $(B)/libmymalloc_noasm.so $(B)/libmymalloc_dbg.so \
     $(B)/bench_alloc $(B)/bench_asm tests-build

$(B)/libmymalloc.so:       $(OBJ_REL)   $(B)/preload_rel.o   ; $(CC) -shared $^ -o $@ $(LDFLAGS)
$(B)/libmymalloc_noasm.so: $(OBJ_NOASM) $(B)/preload_noasm.o ; $(CC) -shared $^ -o $@ $(LDFLAGS)
$(B)/libmymalloc_dbg.so:   $(OBJ_DBG)   $(B)/preload_dbg.o   ; $(CC) -shared $^ -o $@ $(LDFLAGS)

#тесты 
TESTS := test_alloc test_threads test_asm test_death
tests-build: $(addprefix $(B)/,$(TESTS)) $(B)/test_debug

$(B)/test_alloc:   tests/test_alloc.c   $(OBJ_REL) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)
$(B)/test_threads: tests/test_threads.c $(OBJ_REL) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)
$(B)/test_asm:     tests/test_asm.c     $(OBJ_REL) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)
$(B)/test_death:   tests/test_death.c   $(OBJ_REL) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)
$(B)/test_debug:   tests/test_debug.c   $(OBJ_DBG) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

test: tests-build
	@for t in $(TESTS) test_debug; do echo "== $$t"; $(B)/$$t || exit 1; done
	@echo "ALL TESTS PASSED"

# Те же тесты с ThreadSanitizer / AddressSanitizer+UBSan (ловят гонки и UB в самом аллокаторе)
tsan:
	@mkdir -p $(B)/tsan
	$(CC) $(CSTD) -O1 -g -fsanitize=thread -pthread -Iinclude -Isrc -DMM_USE_ASM=0 \
	    tests/test_threads.c src/mm_core.c src/mm_bitmap_c.c -o $(B)/tsan/test_threads
	$(B)/tsan/test_threads
ubsan:
	@mkdir -p $(B)/ubsan
	$(CC) $(CSTD) -O1 -g -fsanitize=address,undefined -pthread -Iinclude -Isrc -DMM_USE_ASM=0 \
	    tests/test_alloc.c src/mm_core.c src/mm_bitmap_c.c -o $(B)/ubsan/test_alloc
	$(B)/ubsan/test_alloc

#бенчмарки (используют системный malloc; подмена через LD_PRELOAD) --
$(B)/bench_alloc: bench/bench_alloc.c ; $(CC) $(CSTD) -O2 -g -pthread $< -o $@
$(B)/bench_asm:   bench/bench_asm.c $(OBJ_REL) ; $(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

bench: all
	sh scripts/run_bench.sh

demo: all
	bash scripts/demo.sh

smoke: all
	sh scripts/smoke_preload.sh

clean: ; rm -rf $(B)

help:
	@echo "make            - собрать всё"
	@echo "make test       - тесты корректности"
	@echo "make tsan       - тест потоков под ThreadSanitizer"
	@echo "make ubsan      - тест под AddressSanitizer + UBSan"
	@echo "make demo       - автоматическая демонстрация для видео"
	@echo "make smoke      - запустить реальные программы под LD_PRELOAD"
	@echo "make bench      - сравнение с glibc malloc (результаты в results/)"

.PHONY: demo all test tests-build tsan ubsan bench smoke clean help
