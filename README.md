# mymalloc — потокобезопасный аллокатор памяти на C с ассемблерным модулем

Аллокатор общего назначения (аналог `malloc/free`) на C17: size-классы, потоковые кэши,
модуль на ассемблере x86-64 (NASM), сравнение с glibc malloc. Подключается к любой программе
без перекомпиляции через `LD_PRELOAD`.

**Видеодемонстрация:** [смотреть на Google Drive](https://drive.google.com/file/d/1cbeC388E7luAulSEqqrtJOZYLDVXnYO5/view?usp=drive_link)

## Возможности

- `malloc`, `free`, `calloc`, `realloc`, `memalign`, `aligned_alloc`, `posix_memalign`,
  `valloc`, `pvalloc`, `reallocarray`, `malloc_usable_size`
- 32 size-класса (16 Б … 8 КиБ); память берётся у ОС напрямую через `mmap`
  (без `malloc`, `brk` и сторонних библиотек)
- Потоковые кэши: быстрый путь `malloc/free` без блокировок
- Возврат неиспользуемой памяти операционной системе (`munmap`)
- Кэш больших блоков, выравнивание до 32 КиБ
- Обнаружение двойного `free` и некорректных указателей; отладочная сборка находит
  use-after-free и освобождение указателя не с начала блока
- Ассемблерный модуль (NASM): поиск свободного блока по битовой карте (`BSF`, пропуск 4 слов за шаг)

## Быстрый старт (Ubuntu / WSL2)

```sh
sudo apt update && sudo apt install -y build-essential nasm gdb valgrind git
make            # собрать библиотеки, тесты и бенчмарки
make test       # тесты корректности
make tsan       # поиск гонок в самом аллокаторе (ThreadSanitizer)
make ubsan      # AddressSanitizer + UBSan
make smoke      # gcc, tar, perl, python... под нашим аллокатором
make bench      # сравнение с glibc (результаты в results/)
make demo       # автоматическая демонстрация для видеозаписи

# Запуск любой программы с нашим аллокатором:
LD_PRELOAD=$PWD/build/libmymalloc.so ls -R /usr
MM_STATS=1 LD_PRELOAD=$PWD/build/libmymalloc.so ls -R /usr      # + статистика в конце
LD_PRELOAD=$PWD/build/libmymalloc_dbg.so ./my_program            # отладочный режим
```

## Результаты

Подробные таблицы, методика и анализ: [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md).
Кратко (Intel Core i5-13420H, WSL2, mymalloc к glibc):

| Нагрузка | Результат |
|---|---|
| Малые блоки, 1 поток | 3–4× быстрее |
| Межпоточный `free` | ≈ 10× быстрее |
| Смешанная и крупная нагрузка | расход памяти на 32–94 % меньше |
| Большие блоки (> 8 КиБ) | существенно медленнее (известное ограничение) |
| Ассемблерный поиск бита (микробенчмарк) | до 2.4× быстрее C |

## Структура

| Путь | Назначение |
|---|---|
| `include/mymalloc.h` | публичный API (`mm_malloc`, `mm_free`, …, `mm_get_stats`) |
| `src/mm_core.c` | ядро: span-ы, size-классы, потоковые кэши, большие блоки |
| `src/asm/mm_asm.asm` | модуль на ассемблере NASM |
| `src/mm_bitmap_c.c` | эталонная реализация поиска бита на C (для тестов и сравнения) |
| `src/preload.c` | экспорт под именами `malloc`/`free`/… для `LD_PRELOAD` |
| `tests/` | тесты: корректность, потоки, ассемблер, обнаружение ошибок, отладочный режим |
| `bench/`, `scripts/` | бенчмарки, сравнение с glibc, проверка на реальных программах, скрипт демонстрации |
| `demo/` | программа с ошибкой для демонстрации отладочного режима |
| `results/` | результаты измерений |
| `docs/ARCHITECTURE.md` | устройство аллокатора, структуры, инварианты |
| `docs/BENCHMARKS.md` | методика и результаты измерений, анализ, эксперимент |
| `docs/ROADMAP.md` | что сделано, планы и известные ограничения |

## Ограничения

Учебный проект, не для промышленного использования. Только Linux x86-64.
Подробный список — в [`docs/ROADMAP.md`](docs/ROADMAP.md).
