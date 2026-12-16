// traduz <libnvmtl_translate.dylib> <lista de .ll> [perfil]: traduz cada shader AIR (texto) da lista e imprime "hash bytes ms nome".
// Serve para comparar velocidade e provar que duas versoes do tradutor dao a mesma saida.
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include <CommonCrypto/CommonDigest.h>
typedef int (*fc_fn)(const char *, const char *, const uint32_t *, const uint32_t *, const uint8_t *const *, size_t, uint8_t **, size_t *, char *, size_t);
#define NA 60000
static void *am[NA][48]; static int an[NA]; static volatile int na;
static void prof(int s) { int i = na++; if (i < NA) an[i] = backtrace(am[i], 48); }
typedef struct { char n[160]; int c; } E; static E fo[9000], in[9000]; static int nf, ni;
static void mais(E *t, int *k, const char *n) { for (int i = 0; i < *k; i++) if (!strcmp(t[i].n, n)) { t[i].c++; return; } if (*k < 9000) { strlcpy(t[*k].n, n, 160); t[(*k)++].c = 1; } }
static int cmp(const void *a, const void *b) { return ((E *)b)->c - ((E *)a)->c; }
int main(int c, char **v) {
    void *h = dlopen(v[1], RTLD_NOW); if (!h) { puts(dlerror()); return 2; }
    fc_fn f = (fc_fn)dlsym(h, "nvmtl_translate_fc"); void (*fr)(uint8_t *, size_t) = dlsym(h, "nvmtl_translate_free"); void (*cap)(uint32_t) = dlsym(h, "nvmtl_translate_set_caps"); if (cap) cap(3);
    FILE *l = fopen(v[2], "r"); char p[2048]; void *w[2]; backtrace(w, 2); int perfil = c > 3; double tot = 0; int ok = 0, rec = 0;
    if (perfil) { signal(SIGPROF, prof); struct itimerval it = {{0, 1000}, {0, 1000}}; setitimer(ITIMER_PROF, &it, 0); }
    while (fgets(p, sizeof p, l)) { p[strcspn(p, "\n")] = 0; FILE *g = fopen(p, "r"); if (!g) continue; fseek(g, 0, 2); long n = ftell(g); rewind(g); char *t = malloc(n + 1); fread(t, 1, n, g); t[n] = 0; fclose(g);
        const char *st = strstr(t, "!air.fragment =") ? "fragment" : strstr(t, "!air.vertex =") ? "vertex" : "kernel"; uint8_t *o = 0; size_t on = 0; char e[512] = {0};
        uint64_t a = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID); int r = f(t, st, 0, 0, 0, 0, &o, &on, e, sizeof e); double ms = (clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - a) / 1e6; tot += ms;
        unsigned char d[32]; if (r == 0) { ok++; CC_SHA256(o, (CC_LONG)on, d); fr(o, on); } else { rec++; CC_SHA256(e, (CC_LONG)strlen(e), d); }
        if (!perfil) printf("%02x%02x%02x%02x%02x%02x %s %zu %.1f %s\n", d[0], d[1], d[2], d[3], d[4], d[5], r ? "RECUSA" : "ok", on, ms, strrchr(p, '/') + 1); free(t); }
    struct itimerval z = {0}; setitimer(ITIMER_PROF, &z, 0); fprintf(stderr, "%d traduzidos, %d recusados, %.0f ms de CPU\n", ok, rec, tot);
    if (perfil) { int T = na < NA ? na : NA; for (int i = 0; i < T; i++) { char vis[48][160]; int nv = 0; for (int j = 2; j < an[i]; j++) { Dl_info q; const char *n = dladdr(am[i][j], &q) && q.dli_sname ? q.dli_sname : "?"; char b[160]; strlcpy(b, n, 160); if (j == 2) mais(fo, &nf, b);
            int ja = 0; for (int k = 0; k < nv; k++) ja |= !strcmp(vis[k], b); if (!ja) { strcpy(vis[nv++], b); mais(in, &ni, b); } } }
        qsort(fo, nf, sizeof(E), cmp); qsort(in, ni, sizeof(E), cmp); puts("-- folha"); for (int i = 0; i < 25 && i < nf; i++) printf("%5.1f%% %s\n", 100.0 * fo[i].c / T, fo[i].n); puts("-- inclusivo"); for (int i = 0; i < 70 && i < ni; i++) printf("%5.1f%% %s\n", 100.0 * in[i].c / T, in[i].n); }
    return 0; }
