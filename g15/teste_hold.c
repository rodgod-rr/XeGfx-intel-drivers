// Prova de shim/include/xg_hold.h fora do kernel: threads prendem e soltam trechos sobrepostos, nos dois modos ao mesmo tempo.
// cc -std=gnu11 -O1 -g -fsanitize=address,undefined g15/teste_hold.c -o /tmp/th && /tmp/th      (e de novo com -fsanitize=thread)
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
typedef unsigned int u_int; typedef unsigned long u_long; typedef uint64_t vm_paddr_t;
#undef PAGE_SIZE
#define PAGE_SIZE 4096ul
#define ptoa(x) ((uint64_t)(x) << 12)
#define atop(x) ((uint64_t)(x) >> 12)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define VPRC_WIRE_COUNT(c) (c)
#define VM_MEMATTR_DEFAULT 0
#define XG_RUN_PAGES 1
#define XG_RUN_USER 4
#define M_WAITOK 1
#define M_ZERO 2
#define panic(...) do { fprintf(stderr, __VA_ARGS__); abort(); } while (0)
#define pause(a, b) usleep(1)
#define atomic_fetchadd_int(p, v) __atomic_fetch_add(p, (u_int)(v), __ATOMIC_ACQ_REL)
#define atomic_fetchadd_long(p, v) __atomic_fetch_add(p, (u_long)(v), __ATOMIC_ACQ_REL)
#define atomic_add_int(p, v) ((void)atomic_fetchadd_int(p, v))
#define atomic_add_long(p, v) ((void)atomic_fetchadd_long(p, v))
#define atomic_load_int(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define atomic_fcmpset_int(p, o, n) __atomic_compare_exchange_n(p, o, n, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)
// mesmos tamanhos do vm_page de verdade (104 bytes), para as contas do slab
typedef struct vm_page { struct { struct { void *slab, *zone; } uma; } plinks; uint64_t phys_addr; volatile u_int ref_count; uint8_t pool; char resto[72]; } *vm_page_t;
struct xg_vm_hold { volatile u_int refs; };
struct xg_vm_run { uint64_t pa; u_long npages; volatile u_long nlive; int kind; void *xm; char *kva; struct xg_vm_hold *hold; struct xg_vm_slab *slab; struct xg_vm_run *pnext; struct vm_page pages[]; };
static pthread_mutex_t xg_vm_mtx = PTHREAD_MUTEX_INITIALIZER;
#define mtx_lock pthread_mutex_lock
#define mtx_unlock pthread_mutex_unlock
static long vivos, holds, travas; static int falha;   // blocos de memoria, wirings do IOKit, falhas de insercao pedidas
static void *xmalloc(size_t n) { __atomic_fetch_add(&vivos, 1, __ATOMIC_RELAXED); return calloc(1, n); }
static void xfree(void *p) { if (p) __atomic_fetch_sub(&vivos, 1, __ATOMIC_RELAXED); free(p); }
#define malloc(n, t, f) xmalloc(n)
#define free(p, t) xfree(p)
#define NP 2048
static struct xg_vm_run *tab[NP], *xg_vm_runs;        // "arvore": o bloco que comeca em cada pagina
static struct xg_vm_run *le(uint64_t pa) { for (long i = (long)MIN(atop(pa), NP - 1); i >= 0; i--) if (tab[i]) return tab[i]; return NULL; }
static struct xg_vm_run *ge(uint64_t pa) { for (u_long i = atop(pa); i < NP; i++) if (tab[i]) return tab[i]; return NULL; }
static int ins(struct xg_vm_run *r) {
    if (falha && rand() % 50 == 0) { travas++; return 12; }
    for (u_long i = 0; i < r->npages; i++) { struct xg_vm_run *o = le(r->pa + ptoa(i)); if (o && o->pa + ptoa(o->npages) > r->pa + ptoa(i)) panic("sobreposicao em %lu\n", (u_long)atop(r->pa) + i); }
    tab[atop(r->pa)] = r; return 0; }
#define XG_VM_RUN_PCTRIE_LOOKUP_LE(t, pa) ((void)(t), le(pa))
#define XG_VM_RUN_PCTRIE_LOOKUP_GE(t, pa) ((void)(t), ge(pa))
#define XG_VM_RUN_PCTRIE_INSERT(t, r) ((void)(t), ins(r))
#define XG_VM_RUN_PCTRIE_REMOVE(t, pa) (tab[atop(pa)] = NULL)
static void xg_vm_page_init(vm_page_t m, uint64_t pa, int ma) { (void)ma; m->phys_addr = pa; }
static void xg_vm_hold_put(struct xg_vm_hold *h) { if (atomic_fetchadd_int(&h->refs, -1) == 1) { __atomic_fetch_sub(&holds, 1, __ATOMIC_RELAXED); free(h, 0); } }
#include "../shim/include/xg_hold.h"

static u_int presas[NP];                               // quantas vezes o teste segura cada pagina
static void solta(vm_page_t m) {
    __atomic_fetch_sub(&presas[atop(m->phys_addr)], 1, __ATOMIC_ACQ_REL);
    if (xg_vm_page_is_userblk(m)) { xg_vm_user_unwire(m); return; }
    struct xg_vm_run *r = (void *)((char *)m - offsetof(struct xg_vm_run, pages));      // caminho antigo: baixa, depois tira da tabela
    if (atomic_fetchadd_int(&m->ref_count, -1) != 1) return;
    if (rand() % 8 == 0) usleep(1);
    mtx_lock(&xg_vm_mtx); tab[atop(r->pa)] = NULL; mtx_unlock(&xg_vm_mtx); xg_vm_hold_put(r->hold); free(r, 0); }
static int antigo(struct xg_vm_hold *h, const unsigned long long *pa, int n, vm_page_t *ma) {
    for (int i = 0; i < n;) {
        mtx_lock(&xg_vm_mtx); struct xg_vm_run *r = le(pa[i]); bool ok = false;
        if (r && pa[i] < r->pa + ptoa(r->npages)) { if (r->kind != XG_RUN_USER) { mtx_unlock(&xg_vm_mtx); return i; }
            ma[i] = &r->pages[atop(pa[i] - r->pa)]; ok = xg_vm_user_rewire(r, ma[i]); }
        else { r = malloc(sizeof *r + sizeof(struct vm_page), 0, 0); r->pa = pa[i]; r->npages = r->nlive = 1; r->kind = XG_RUN_USER; r->hold = h; r->pages[0].phys_addr = pa[i];
            r->pages[0].ref_count = 1; if ((ok = ins(r) == 0)) { atomic_add_int(&h->refs, 1); ma[i] = &r->pages[0]; } else free(r, 0); }
        mtx_unlock(&xg_vm_mtx); if (ok) i++; else usleep(1); }
    return n; }
static int prende(int bloco, const unsigned long long *pa, int n, vm_page_t *ma, u_long *runs) {
    struct xg_vm_hold *h = malloc(sizeof *h, 0, 0); h->refs = 1; __atomic_fetch_add(&holds, 1, __ATOMIC_RELAXED); int outro;
    int k = bloco ? xg_vm_hold_blocks(h, pa, n, ma, &outro, runs) : antigo(h, pa, n, ma);
    for (int i = 0; i < k; i++) { if (ma[i]->phys_addr != pa[i]) panic("pagina errada em %d\n", i); __atomic_fetch_add(&presas[atop(pa[i])], 1, __ATOMIC_ACQ_REL); }
    xg_vm_hold_put(h); return k; }
static int misto = 1, voltas = 4000;
static void *fio(void *a) {
    unsigned s = (unsigned)(uintptr_t)a * 7919 + 1; enum { V = 6, M = 600 }; static _Thread_local vm_page_t ma[V][M]; int nn[V] = {0}; unsigned long long pa[M];
    for (int t = 0; t < voltas; t++) { int v = rand_r(&s) % V;
        if (nn[v]) { for (int i = 0; i < nn[v]; i++) { vm_page_t m = ma[v][i]; if (VPRC_WIRE_COUNT(atomic_load_int(&m->ref_count)) == 0) panic("solta sem dono\n"); solta(m); } nn[v] = 0; continue; }
        int n = 1 + rand_r(&s) % M, k = 0; u_long base = rand_r(&s) % 1400;
        while (k < n) { int c = 1 + rand_r(&s) % (rand_r(&s) % 3 ? 4 : 300); for (int j = 0; j < c && k < n; j++) pa[k++] = ptoa(1 + (base + (u_long)j) % 1990); base = rand_r(&s) % 1400; }
        u_long runs = 0; nn[v] = prende(misto ? rand_r(&s) % 3 != 0 : 1, pa, n, ma[v], &runs); if (nn[v] != n) panic("faltou pagina\n"); }
    for (int v = 0; v < V; v++) for (int i = 0; i < nn[v]; i++) solta(ma[v][i]);
    return NULL; }
static int limpo(const char *q) { int r = 0; for (int i = 0; i < NP; i++) r += tab[i] && tab[i]->kind == XG_RUN_USER; int ok = !r && !holds; printf("%s %-34s sobras: %d blocos, %ld wirings, %ld memorias\n", ok ? "ok  " : "ERRO", q, r, holds, vivos); return ok; }
int main(int c, char **v) {
    if (c > 1) voltas = atoi(v[1]);
    unsigned long long pa[1000]; vm_page_t ma[1000], mb[1000]; u_long runs = 0; int ok = 1;
    for (int i = 0; i < 1000; i++) pa[i] = ptoa(5 + i);
    ok &= prende(1, pa, 1000, ma, &runs) == 1000 && runs <= 8; printf("%s 1000 paginas juntas em %lu blocos\n", ok ? "ok  " : "ERRO", runs);
    for (int i = 0; i < 1000; i += 2) solta(ma[i]);                 // buracos, e presa de novo com os vizinhos vivos
    runs = 0; ok &= prende(1, pa, 1000, mb, &runs) == 1000 && runs == 0;
    for (int i = 1; i < 1000; i += 2) solta(ma[i]);
    for (int i = 0; i < 1000; i++) solta(mb[i]);
    ok &= limpo("solta e prende de novo") && vivos == 0;
    struct xg_vm_run *g = malloc(sizeof *g + 4 * sizeof(struct vm_page), 0, 0); g->pa = ptoa(300); g->npages = g->nlive = 4; g->kind = XG_RUN_PAGES; tab[300] = g;
    runs = 0; int k = prende(1, pa, 1000, ma, &runs); ok &= k == 295; for (int i = 0; i < k; i++) solta(ma[i]);  // para na memoria do driver
    ok &= limpo("recusa memoria do driver"); tab[300] = NULL; free(g, 0);
    for (int m = 0; m < 2; m++) { misto = m; for (falha = 0; falha < 2; falha++) { pthread_t t[6]; for (uintptr_t i = 0; i < 6; i++) pthread_create(&t[i], 0, fio, (void *)(i + 1)); for (int i = 0; i < 6; i++) pthread_join(t[i], 0);
        char q[60]; snprintf(q, sizeof q, "6 threads, %s%s", m ? "modos misturados" : "so blocos", falha ? ", faltando no" : ""); ok &= limpo(q) && vivos == 0; for (int i = 0; i < NP; i++) ok &= presas[i] == 0; } }
    printf("%s (falhas de insercao simuladas: %ld)\n", ok ? "tudo certo" : "FALHOU", travas); return !ok; }
