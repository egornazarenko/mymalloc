#!/bin/sh
# Запускает реальные программы с подменой malloc на наш аллокатор.
# Если программа отработала так же, как с glibc malloc - тест пройден.
LIB="$(cd "$(dirname "$0")/.." && pwd)/build/libmymalloc.so"
[ -f "$LIB" ] || { echo "сначала: make"; exit 1; }
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
fail=0

run() {  # run <имя> <команда...>
    name=$1; shift
    "$@" >"$TMP/ref.out" 2>&1;                      ref=$?
    LD_PRELOAD="$LIB" "$@" >"$TMP/my.out" 2>&1;     my=$?
    if [ $ref -eq $my ] && cmp -s "$TMP/ref.out" "$TMP/my.out"; then
        echo "OK    $name"
    else
        echo "FAIL  $name (код $ref / $my)"; fail=1
    fi
}

cat > "$TMP/t.c" <<'CEOF'
#include <stdio.h>
#include <stdlib.h>
int main(void){ long s=0; for(int i=0;i<1000;i++){ int *a=malloc(100*sizeof *a); a[i%100]=i; s+=a[i%100]; free(a);} printf("%ld\n",s); return 0; }
CEOF

run "ls -R /usr/include"          sh -c 'ls -R /usr/include | sort | md5sum'
run "find /usr/lib | sort"        sh -c 'find /usr/lib -maxdepth 3 2>/dev/null | sort | md5sum'
run "sort большого файла"         sh -c 'seq 1 300000 | sort -R --random-source=/dev/zero | md5sum'
run "gcc -c (компиляция)"         sh -c "gcc -O2 -c $TMP/t.c -o $TMP/t.o && echo compiled"
run "gcc + запуск"                sh -c "gcc -O2 $TMP/t.c -o $TMP/t && $TMP/t"
run "tar | gzip | gunzip"         sh -c 'tar cf - /usr/include 2>/dev/null | gzip -c | gunzip -c | md5sum'
run "awk"                         sh -c 'seq 1 200000 | awk "{a[\$1%1000]+=\$1} END{s=0; for(k in a) s+=a[k]; print s}"'
command -v python3 >/dev/null && run "python3 (много аллокаций)" python3 -c 'import json; d=[{"k":i,"v":str(i)*3} for i in range(100000)]; print(len(json.dumps(d)))'
command -v perl    >/dev/null && run "perl"   perl -e '@a=map{$_*2}1..200000; %h=map{$_=>1}@a; print scalar(keys %h),"\n"'
command -v sqlite3 >/dev/null && run "sqlite3" sqlite3 :memory: 'create table t(a,b); with recursive c(x) as (select 1 union all select x+1 from c where x<50000) insert into t select x, x*2 from c; select sum(b) from t;'

[ $fail -eq 0 ] && echo "ВСЕ ПРОГРАММЫ ОТРАБОТАЛИ ОДИНАКОВО" || { echo "ЕСТЬ РАСХОЖДЕНИЯ"; exit 1; }
