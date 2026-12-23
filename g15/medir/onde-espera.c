// Onde cada fio de um programa NOSSO passa o tempo, contando a ESPERA (relogio de parede), sem sample/spindump: a cada ~1 ms
// para cada fio por um instante, le a pilha pelos ponteiros de quadro e solta.
//   clang -O1 -dynamiclib g15/medir/onde-espera.c -o out/onde-espera.dylib
//   DYLD_INSERT_LIBRARIES=out/onde-espera.dylib [CONTEM=<pedaco de simbolo>] out/zoom-passos 2
// So conta entre onde_espera(1) e onde_espera(0), que o programa chama por dlsym. CONTEM: so pilhas com esse simbolo (ex.: CG5Queue);
// sem ele, so o fio principal. No fim: FOLHA (topo da pilha) e DENTRO (qualquer altura), em % das fotos escolhidas.
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define N 60000
#define P 48
static uint64_t pil[N][P]; static uint8_t tam[N], prin[N]; static volatile int n, liga, voltas; static mach_port_t eu, principal;
static void *fio(void *x) { (void)x; eu = mach_thread_self();
    for (;;) { usleep(1000); if (!liga) continue; thread_act_array_t v; mach_msg_type_number_t q; if (task_threads(mach_task_self(), &v, &q)) continue; voltas++;
        for (unsigned i = 0; i < q; i++) { const int k = n; if (v[i] == eu || k >= N || thread_suspend(v[i])) { mach_port_deallocate(mach_task_self(), v[i]); continue; }
            x86_thread_state64_t s; mach_msg_type_number_t c = x86_THREAD_STATE64_COUNT; int t = 0;
            if (!thread_get_state(v[i], x86_THREAD_STATE64, (thread_state_t)&s, &c)) { pil[k][t++] = s.__rip; uint64_t f = s.__rbp, r[2]; vm_size_t g;
                // a funcao do topo costuma ser uma chamada ao kernel, sem quadro proprio: o retorno esta em rsp
                if (!vm_read_overwrite(mach_task_self(), s.__rsp, 8, (vm_address_t)r, &g)) pil[k][t++] = r[0];
                while (t < P && f && !(f & 7) && !vm_read_overwrite(mach_task_self(), f, 16, (vm_address_t)r, &g)) { pil[k][t++] = r[1]; if (r[0] <= f) break; f = r[0]; } }
            thread_resume(v[i]); tam[k] = t; prin[k] = v[i] == principal; n = k + 1; mach_port_deallocate(mach_task_self(), v[i]); }
        vm_deallocate(mach_task_self(), (vm_address_t)v, q * sizeof *v); }
    return 0; }
__attribute__((visibility("default"))) void onde_espera(int v) { liga = v; }
static int nome(uint64_t p, char *b, size_t t) { Dl_info i; if (!p || !dladdr((void *)p, &i) || !i.dli_sname) return 0; const char *l = strrchr(i.dli_fname, '/'); snprintf(b, t, "%s %s", l ? l + 1 : i.dli_fname, i.dli_sname); return 1; }
struct L { char s[200]; int c; }; static struct L f[6000], g[6000]; static int nf, ng;
static void soma(struct L *v, int *q, const char *s) { for (int i = 0; i < *q; i++) if (!strcmp(v[i].s, s)) { v[i].c++; return; } if (*q < 6000) { snprintf(v[*q].s, 200, "%s", s); v[(*q)++].c = 1; } }
static int cmp(const void *a, const void *b) { return ((const struct L *)b)->c - ((const struct L *)a)->c; }
static void fim(void) { liga = 0; usleep(5000); const char *q = getenv("CONTEM"); int t = 0; static char vis[P][200];
    for (int k = 0; k < n; k++) { int nv = 0, ok = q ? 0 : prin[k]; char topo[200] = "?";
        for (int j = 0; j < tam[k]; j++) { char b[200]; if (!nome(pil[k][j], b, sizeof b)) continue; if (!nv) strcpy(topo, b); if (q && strstr(b, q)) ok = 1; int ja = 0; for (int m = 0; m < nv; m++) ja |= !strcmp(vis[m], b); if (!ja) strcpy(vis[nv++], b); }
        if (!ok) continue; t++; soma(f, &nf, topo); for (int m = 0; m < nv; m++) soma(g, &ng, vis[m]); }
    if (!voltas) return; qsort(f, nf, sizeof *f, cmp); qsort(g, ng, sizeof *g, cmp); fprintf(stderr, "ONDE %d voltas, %d fotos escolhidas = %.0f%% do tempo\n", voltas, t, 100.0 * t / voltas);
    for (int i = 0; i < nf && i < 14; i++) fprintf(stderr, "FOLHA %5.1f%% %s\n", 100.0 * f[i].c / t, f[i].s);
    for (int i = 0; i < ng && i < 75; i++) fprintf(stderr, "DENTRO %5.1f%% %s\n", 100.0 * g[i].c / t, g[i].s); }
__attribute__((constructor)) static void ini(void) { principal = mach_thread_self(); atexit(fim); pthread_t t; pthread_create(&t, 0, fio, 0); }
