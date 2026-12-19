#!/bin/sh
# Сравнение нашего аллокатора с glibc malloc. Результаты: results/bench_<дата>.csv
# Использование: scripts/run_bench.sh [число_повторов]   (по умолчанию 3, берётся лучшее время)
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="$ROOT/build"
REPS=${1:-3}
OUT="$ROOT/results/bench_$(date +%Y%m%d_%H%M%S).csv"
mkdir -p "$ROOT/results"
NCPU=$(nproc)
THREADS=${THREADS:-"1 2 4 8"}
OPS=${OPS:-}

echo "allocator,workload,threads,ops,seconds,mops,peak_rss_kib,live_peak_kib" > "$OUT"

best() {  # best <preload_lib|""> <workload> <threads>  -> строка CSV с наименьшим временем из REPS запусков
    lib=$1; w=$2; t=$3; i=0; bestline=""; bestt=999999
    while [ $i -lt $REPS ]; do
        if [ -n "$lib" ]; then line=$(LD_PRELOAD="$lib" "$B/bench_alloc" "$w" "$t" $OPS)
        else line=$("$B/bench_alloc" "$w" "$t" $OPS); fi
        sec=$(echo "$line" | cut -d, -f4)
        if [ "$(echo "$sec $bestt" | awk '{print ($1<$2)}')" = 1 ]; then bestt=$sec; bestline=$line; fi
        i=$((i+1))
    done
    echo "$bestline"
}

for w in fixed random mixed large handoff; do
    for t in $THREADS; do
        [ "$w" = handoff ] && [ "$t" != 1 ] && continue
        for spec in "glibc:" "mymalloc:$B/libmymalloc.so" "mymalloc-noasm:$B/libmymalloc_noasm.so"; do
            name=${spec%%:*}; lib=${spec#*:}
            echo "[$name] $w threads=$t" >&2
            echo "$name,$(best "$lib" "$w" "$t")" >> "$OUT"
        done
    done
done

echo >&2; echo "Логических ядер: $NCPU. Файл: $OUT" >&2
echo >&2
# Таблица: Mops/s и пиковая память
awk -F, 'NR>1 { k=$2" x"$3; if(!(k in seen)){seen[k]=1; order[++n]=k}; v[k,$1]=$6; m[k,$1]=$7 }
 END { printf "%-14s %10s %10s %10s | %10s %10s\n","workload","glibc","mymalloc","no-asm","RSS glibc","RSS my";
       printf "%-14s %10s %10s %10s | %10s %10s\n","","Mops/s","Mops/s","Mops/s","KiB","KiB";
       for(i=1;i<=n;i++){k=order[i]; printf "%-14s %10s %10s %10s | %10s %10s\n",k,v[k,"glibc"],v[k,"mymalloc"],v[k,"mymalloc-noasm"],m[k,"glibc"],m[k,"mymalloc"]} }' "$OUT"
