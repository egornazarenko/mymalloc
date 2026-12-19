#!/bin/bash
# Автоматическая демонстрация проекта для видеозаписи (озвучка не нужна:
# каждый шаг подписан на экране). Запуск:   make demo     или     scripts/demo.sh
# Скорость: PAUSE=3 scripts/demo.sh   (секунд паузы между шагами, по умолчанию 3)
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1
PAUSE=${PAUSE:-3}
LIB="$ROOT/build/libmymalloc.so"
DBG="$ROOT/build/libmymalloc_dbg.so"

title()  { clear; printf '\n\033[1;36m================================================================\033[0m\n'
           printf '\033[1;33m  %s\033[0m\n' "$1"
           printf '\033[1;36m================================================================\033[0m\n\n'; sleep "${TITLE_PAUSE:-2}"; }
say()    { printf '\033[1;32m$ %s\033[0m\n' "$*"; sleep 1; }
run()    { say "$*"; bash -c "$*"; echo; }
pause()  { sleep "$PAUSE"; }

title "mymalloc: аллокатор памяти на C + ассемблер x86-64 (NASM)"
echo "  Реализовано: malloc / free / calloc / realloc / memalign"
echo "  size-классы · потоковые кэши · возврат памяти ОС · подмена через LD_PRELOAD"
echo; ls --color=auto; pause; pause

title "1. Сборка проекта с нуля (C + NASM)"
run "make clean >/dev/null; make 2>&1 | grep -E 'nasm -f|-shared|error|warning' | cut -c1-110; echo; echo 'сборка завершена'"
run "ls -1 build/*.so"
pause

title "2. Тесты корректности"
run "make test 2>&1 | tail -30"
pause

title "3. Проверка многопоточности: ThreadSanitizer (поиск гонок)"
run "make tsan 2>&1 | tail -3"
pause

title "4. Ассемблерный модуль (NASM): тест против эталона на C"
run "sed -n '24,55p' src/asm/mm_asm.asm"
pause
run "build/test_asm"
pause

title "5. Подмена malloc в реальных программах (LD_PRELOAD)"
run "ls -lh build/libmymalloc.so"
say "LD_PRELOAD=build/libmymalloc.so sh -c 'grep libmymalloc /proc/\$\$/maps | head -2'"
LD_PRELOAD="$LIB" sh -c 'grep libmymalloc /proc/$$/maps | head -2'; echo; pause
run "MM_STATS=1 LD_PRELOAD=$LIB ls -R /usr/include | wc -l"
pause
run "scripts/smoke_preload.sh"
pause

title "6. Обнаружение ошибок программиста: запись после free"
run "cat demo/demo_bug.c"
pause
run "gcc demo/demo_bug.c -o build/demo_bug"
say "./build/demo_bug                                     # обычный malloc"
./build/demo_bug; echo; pause
say "LD_PRELOAD=build/libmymalloc_dbg.so ./build/demo_bug   # наш аллокатор, отладочный режим"
LD_PRELOAD="$DBG" ./build/demo_bug; echo "(код возврата: $?)"; echo; pause

title "7. Сравнение с glibc malloc"
for w in fixed random mixed; do
    echo "--- сценарий: $w, 1 поток ---"
    say "./build/bench_alloc $w 1 1000000                       # glibc"
    ./build/bench_alloc $w 1 1000000
    say "LD_PRELOAD=build/libmymalloc.so ./build/bench_alloc $w 1 1000000   # mymalloc"
    LD_PRELOAD="$LIB" ./build/bench_alloc $w 1 1000000
    echo
done
echo "  формат: сценарий, потоки, операций, секунд, млн операций/с, пиковый RSS KiB, живых данных KiB"
pause; pause

title "8. Микробенчмарк: ассемблер против C"
run "build/bench_asm"
pause; pause

title "Итог"
echo "  ✔ собственный malloc/free на mmap, без сторонних библиотек"
echo "  ✔ тесты, ThreadSanitizer, AddressSanitizer/UBSan"
echo "  ✔ работает в gcc, tar, perl, python под LD_PRELOAD"
echo "  ✔ ассемблерный модуль NASM (поиск бита ускорен до 2.5x)"
echo "  ✔ сравнение с glibc, слабые места описаны в docs/BENCHMARKS.md"
echo; echo "  Документация: README.md, docs/"
sleep 5
