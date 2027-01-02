#!/bin/bash
# xe-live, with the plugin's own code: without the file, with an empty one and with any first number but 0 everything is on; 0 turns all of it off; of the
# second number only the choices count, and the bits of 0.3.1 that no longer exist change nothing; a file that may not be looked at gives none.
set -eu; cd "$(dirname "$0")/../.."; T=$(mktemp -d); trap 'chmod -R u+rwx "$T"; rm -rf "$T"' EXIT; mkdir "$T/d"
sed -n '/^#define NVMTL_XE_LIVE_MEASURE/,/^unsigned nvmtl_xe_opt_start/p' plugin/NVMTLObjects.m > "$T/c.h"
[ "$(grep -c '"/Library/GPUBundles/nvmtl-xe/xe-live"' "$T/c.h")" = 3 ] || { echo "the code moved: look at the sed line"; exit 1; }
sed -i '' "s#/Library/GPUBundles/nvmtl-xe/xe-live#$T/d/xe-live#" "$T/c.h"
cat > "$T/t.c" <<'C'
#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define nvlog(...) ((void)0)
static _Atomic int gXeLiveLazy;
#include "c.h"
static void say(void) { const int on = nvmtl_xe_on(); printf("%d %d %u | %d %u\n", on, nvmtl_xe_measure(), nvmtl_xe_opt(), nvmtl_xe_on_start(), nvmtl_xe_opt_start()); }
/* t FILE A B: the file changes while the process runs, as `echo A > FILE` does it */
int main(int n, char **v) { say(); if (n < 3) return 0;
    for (int i = 2; i < n; i++) { usleep(20000); FILE *f = fopen(v[1], "w"); if (!f) return 1; fprintf(f, "%s\n", v[i]); fclose(f); usleep(300000); nvmtl_xe_live_tick(); say(); } return 0; }
C
clang -O1 -Wall -Wno-unused-function -I"$T" "$T/t.c" -o "$T/t"
n=0; ve() { r=$("$T/t"); [ "$r" = "$2" ] && { echo "ok $1"; } || { echo "FAIL $1: $r, not $2"; n=1; }; }
f=$T/d/xe-live; on="1 0 0 | 1 0"
ve "no file: on" "$on"
: > "$f"; ve "an empty file: on" "$on"
echo "# nothing here" > "$f"; ve "no number in it: on" "$on"
echo 0 > "$f"; ve "a 0 turns all of it off" "0 0 0 | 0 0"
echo "0 1945959307" > "$f"; ve "a 0 also with a second number" "0 0 0 | 0 0"
echo 1 > "$f"; ve "a 1: on" "$on"
echo "1981833728 65306625" > "$f"; ve "the defaults of 0.3.1: on, no choice" "$on"
echo "1979736576 1" > "$f"; ve "a file from 0.2: on, no choice" "$on"
echo "1981833728 1139048449" > "$f"; ve "0.3.1 with the low-latency encoder" "1 0 1073741824 | 1 1073741824"
echo "1981833728 1945959307" > "$f"; ve "all of the choices" "1 0 1879048192 | 1 1879048192"
echo "1 2147483648" > "$f"; ve "pieces of pages wait again (a choice that turns off)" "1 0 2147483648 | 1 2147483648"
for b in 1024 4096 8192 1048576 8388608 16777216 33554432 67108864 134217728; do
  echo "1 $b" > "$f"; ve "$b in a file of today counts" "1 0 $b | 1 $b"
  echo "1981833728 $b" > "$f"; ve "$b in a file from 0.3.1 does not" "$on"; done
echo "4194305 8388608" > "$f"; ve "a choice next to the CPU profile" "1 1 8388608 | 1 8388608"
echo "1 131072" > "$f"; ve "the time of each pass, for measuring" "1 0 131072 | 1 131072"
echo "4194305" > "$f"; ve "the CPU profile, for measuring" "1 1 0 | 1 0"
echo 1 > "$f"; r=$("$T/t" "$f" 0 "1 268435456" 1 | tr '\n' ';'); w="$on;0 0 0 | 0 0;1 0 268435456 | 1 268435456;$on;"; [ "$r" = "$w" ] && echo "ok while a process runs" || { echo "FAIL while a process runs: $r, not $w"; n=1; }
chmod 000 "$T/d"; ve "a file that may not be looked at: none" "0 0 0 | 0 0"
exit $n
