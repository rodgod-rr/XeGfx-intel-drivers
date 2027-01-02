#!/bin/bash
# The size of the store of ready pages (shim/src/fbsd/xg_vm.c, the code itself): by the desktop, by hand, with the boot-args,
# and with the desktop's size arriving while the boot defaults run.
set -euo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)"; T=$(mktemp -d); trap 'rm -r "$T"' EXIT
awk '/^\/\* what the pool.s size comes from/{p=1} /^xg_vm_pool_info\(/{exit} p{l[++n]=$0} END{for(i=1;i<n;i++)print l[i]}' "$R/shim/src/fbsd/xg_vm.c" > "$T/real.c"
grep -q '^xg_vm_defaults' "$T/real.c"
cat > "$T/t.c" <<'C'
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "xg_pgstat.h"
#define EINVAL 22
#define atomic_load_int(p) __atomic_load_n(p, __ATOMIC_RELAXED)
#define atomic_store_int(p, v) __atomic_store_n(p, v, __ATOMIC_RELAXED)
#define atomic_store_rel_int(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define atomic_thread_fence_seq_cst() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define printf(...) ((void)0)
static unsigned long long mem = 16ull << 30; static const char *args = "";
unsigned long long xg_vm_x_memsize(void) { return mem; }
int xg_vm_x_boot_flag(const char *n) { const char *a = strstr(args, n); return a && (a[strlen(n)] == 0 || a[strlen(n)] == ' '); }
int xg_vm_guard, xg_vm_hold_block, xg_vm_chunk, xg_vm_stretch, kpages; int xg_vm_kpages_set(int n) { kpages = n; return 0; } static _Atomic int cap = -1;
int xg_vm_trace_set(int on) { (void)on; return 0; } int xg_vm_loose; int xg_vm_loose_set(int on) { xg_vm_loose = on; return 0; }
int xg_vm_pool_set(int mb) { if (mb < 0 || mb > 2048) return EINVAL; atomic_store(&cap, mb); return 0; }
#include "real.c"
#undef printf
static int bad, n;
static void is(const char *w, int got, int want) { n++; if (got != want) { bad++; printf("ERRO %s: %d, esperado %d\n", w, got, want); } }
static void boot(const char *a) { args = a; atomic_store(&cap, -1); xg_pool_base = xg_pool_desk = xg_pool_byhand = 0; xg_vm_chunk = xg_vm_stretch = xg_vm_loose = 0; }
static void *d(void *x) { xg_vm_defaults(); return x; }
static void *k(void *x) { xg_vm_pool_desktop(3840, 2160); return x; }
static void *m(void *x) { xg_vm_pool_hand(200); return x; }
int main(void) {
	const unsigned long long G = 1ull << 30;
	is("1080p", xg_vm_pool_desk_mb(1920, 1080, 16 * G), 32); is("1440p", xg_vm_pool_desk_mb(2560, 1440, 16 * G), 64);
	is("1800p", xg_vm_pool_desk_mb(3200, 1800, 16 * G), 96); is("4K", xg_vm_pool_desk_mb(3840, 2160, 16 * G), 128);
	is("4K, 8 GB", xg_vm_pool_desk_mb(3840, 2160, 8 * G), 128); is("4K, 4 GB", xg_vm_pool_desk_mb(3840, 2160, 4 * G), 64);
	is("5K", xg_vm_pool_desk_mb(5120, 2880, 16 * G), 240); is("8K", xg_vm_pool_desk_mb(7680, 4320, 64 * G), 256);
	/* loose chunks (-xegfxvmloose): off unless asked for, and then the only kind also with more than 48 GB */
	for (int g = 16; g <= 64; g += 48) { mem = (unsigned long long)g * G; const int big = g == 64;
		boot(""); xg_vm_defaults(); is("solto: desligado", xg_vm_loose, 0); is("solto: blocos", xg_vm_chunk, big ? 0 : 16);
		boot("-xegfxvmloose"); xg_vm_defaults(); is("solto: ligado", xg_vm_loose, 1); is("solto: com blocos", xg_vm_chunk, 16); is("solto: reserva", atomic_load(&cap), 64); is("solto: trechos", xg_vm_stretch, 1);
		boot("-xegfxnochunk -xegfxvmloose"); xg_vm_defaults(); is("nochunk vale mais", xg_vm_loose + xg_vm_chunk, 0); }
	mem = 16 * G;
	is("0", xg_vm_pool_desk_mb(0, 1080, 16 * G), 0); is("absurdo", xg_vm_pool_desk_mb(1u << 31, 9, 16 * G), 0);
	boot(""); xg_vm_defaults(); is("em blocos, por padrao", xg_vm_stretch, 1);
	boot(""); xg_vm_defaults(); is("folhas, por padrao", kpages, 256); boot("-xegfxnochunk"); xg_vm_defaults(); is("folhas, nao com -xegfxnochunk", kpages, 0);
	boot("-xegfxnochunk"); xg_vm_defaults(); is("em blocos, nao com -xegfxnochunk", xg_vm_stretch, 0);
	boot(""); xg_vm_defaults(); is("em blocos, por padrao", xg_vm_stretch, 1); is("boot", cap, 64); xg_vm_pool_desktop(1920, 1080); is("1080p fica", cap, 64);
	xg_vm_pool_desktop(3840, 2160); is("vai a 4K", cap, 128); xg_vm_pool_desktop(1920, 1080); is("volta", cap, 64);
	is("a mao", xg_vm_pool_hand(200), 0); xg_vm_pool_desktop(3840, 2160); is("a mao fica", cap, 200);
	is("0 a mao", xg_vm_pool_hand(0), 0); xg_vm_pool_desktop(1920, 1080); is("desligada fica", cap, 0);
	is("invalido", xg_vm_pool_hand(-2), EINVAL); is("invalido nao muda", cap, 0);
	xg_vm_pool_desktop(3840, 2160); is("-1", xg_vm_pool_hand(-1), 0); is("volta a seguir", cap, 128);
	boot(""); xg_vm_pool_desktop(3840, 2160); is("antes do boot nao liga", cap, -1); xg_vm_defaults(); is("e vale depois", cap, 128);
	boot("-xegfxnochunk"); xg_vm_defaults(); xg_vm_pool_desktop(3840, 2160); is("sem blocos", cap, -1);
	is("sem blocos, -1", xg_vm_pool_hand(-1), 0); is("sem blocos, nada", cap, -1);
	boot(""); xg_vm_defaults(); is("por padrao, 64 MB", cap, 64);
	boot("-xegfxnochunk"); xg_vm_defaults(); is("-xegfxnochunk, bloco", xg_vm_chunk, 0); is("-xegfxnochunk, folhas", kpages, 0);
	mem = 64 * G; boot(""); xg_vm_defaults(); is("64 GB, bloco", xg_vm_chunk, 0); is("64 GB, em blocos", xg_vm_stretch, 0); is("64 GB, folhas", kpages, 0);
	xg_vm_pool_desktop(3840, 2160); is("64 GB, sem reserva", cap, -1);
	boot("-xegfxchunk"); xg_vm_defaults(); is("64 GB com -xegfxchunk, bloco", xg_vm_chunk, 16); is("64 GB com -xegfxchunk, reserva", cap, 64); is("64 GB com -xegfxchunk, folhas", kpages, 256); is("64 GB com -xegfxchunk, em blocos", xg_vm_stretch, 1);
	boot("-xegfxchunk -xegfxnochunk"); xg_vm_defaults(); is("os dois: vale o nochunk", xg_vm_chunk, 0);
	mem = 48 * G; boot(""); xg_vm_defaults(); is("48 GB, bloco", xg_vm_chunk, 16); is("48 GB, reserva", cap, 64); mem = 48 * G + 1; boot(""); xg_vm_defaults(); is("pouco mais de 48 GB, bloco", xg_vm_chunk, 0);
	mem = 16 * G;
	int lost = 0; for (int i = 0; i < 20000; i++) { pthread_t a, b; boot(""); pthread_create(&a, 0, d, 0); pthread_create(&b, 0, k, 0); pthread_join(a, 0); pthread_join(b, 0); lost += cap != 128; }
	is("os dois juntos, 20000 vezes", lost, 0);
	lost = 0; for (int i = 0; i < 10000; i++) { pthread_t a, b, c; boot(""); pthread_create(&a, 0, d, 0); pthread_create(&b, 0, k, 0); pthread_create(&c, 0, m, 0); pthread_join(a, 0); pthread_join(b, 0); pthread_join(c, 0); lost += cap != 200; }
	is("a mao junto com os dois, 10000 vezes", lost, 0);
	printf("%s: %d de %d\n", bad ? "FALHOU" : "ok", n - bad, n); return bad != 0; }
C
clang -O2 -Wno-everything -I"$R/shim/include" -I"$T" "$T/t.c" -o "$T/t"; "$T/t"
