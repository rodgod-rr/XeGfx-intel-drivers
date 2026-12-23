// Conta e cronometra as chamadas do Mesa/libdrm ao XeGfx (por ioctl do DRM) dentro de um processo. So leitura.
//   clang -dynamiclib -O2 -framework IOKit g15/medir/chamadas.c -o out/chamadas.dylib
//   DYLD_INSERT_LIBRARIES=out/chamadas.dylib NVMTL_PROCESS_ENV=1 out/compor 3     (no fim: o penultimo segundo, por chamada)
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
enum { SEG = 120 };
static _Atomic unsigned qt[SEG][257]; static _Atomic unsigned long long ns[SEG][257]; static uint64_t t0;
static void nota(unsigned k, uint64_t a, uint64_t b) { if (!t0) t0 = a; unsigned s = (unsigned)((a - t0) / 1000000000ull); if (s >= SEG) return; atomic_fetch_add(&qt[s][k], 1); atomic_fetch_add(&ns[s][k], b - a); }
static kern_return_t m(mach_port_t c, uint32_t sel, const uint64_t *in, uint32_t nin, const void *is, size_t isz, uint64_t *out, uint32_t *nout, void *os, size_t *osz) {
    const uint64_t a = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); kern_return_t r = IOConnectCallMethod(c, sel, in, nin, is, isz, out, nout, os, osz);
    nota(sel == 0 && nin == 3 ? (unsigned)(in[1] & 0xff) : 256, a, clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); return r; }
static kern_return_t e(mach_port_t c, uint32_t sel, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout) {
    const uint64_t a = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); kern_return_t r = IOConnectCallScalarMethod(c, sel, in, nin, out, nout);
    nota(sel == 0 && nin == 3 ? (unsigned)(in[1] & 0xff) : 256, a, clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); return r; }
static int finge; __attribute__((constructor)) static void ini(void) { const char *v = getenv("FINGE"); finge = v && *v == '1'; }   // FINGE=1: como se o kext novo ja estivesse instalado
static int i(int fd, unsigned long req, void *arg) {   // a libdrm usa o no quando o processo pode abri-lo
    const uint64_t a = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); int r = ioctl(fd, req, arg); const int er = errno; const unsigned g = (req >> 8) & 0xff;
    if (finge && g == 'd' && (req & 0xff) == 0xc3 && r == 0) ((unsigned *)arg)[7] = 1;   // o aviso que o kernel novo da: nenhuma trava com erro
    if (g == 'd' || g == 'N') nota(g == 'd' ? (unsigned)(req & 0xff) : 256, a, clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); errno = er; return r; }
__attribute__((used, section("__DATA,__interpose"))) static struct { const void *n, *v; } it[] = { { m, IOConnectCallMethod }, { e, IOConnectCallScalarMethod }, { i, ioctl } };
static const char *nome(int k) { switch (k) { case 0x69: return "EXECBUFFER2"; case 0x64: return "MMAP_OFFSET (0x64)"; case 0x5b: return "GEM_CREATE"; case 0x3c: return "GEM_CREATE_EXT"; case 0x72: return "RESET_STATS";
    case 0x73: return "USERPTR"; case 0x09: return "GEM_CLOSE"; case 0xbf: return "SYNCOBJ_CREATE"; case 0xc0: return "SYNCOBJ_DESTROY"; case 0xc3: return "SYNCOBJ_WAIT"; case 0xc4: return "SYNCOBJ_RESET"; case 0xc5: return "SYNCOBJ_SIGNAL";
    case 0xca: return "TIMELINE_WAIT"; case 0xcb: return "TIMELINE_QUERY"; case 0xcd: return "TIMELINE_SIGNAL"; case 0x6c: return "GEM_WAIT"; case 0x7a: return "VM_BIND?"; case 256: return "outras (mapear/desmapear)"; default: return ""; } }
__attribute__((destructor)) static void fim(void) { int u = 0; for (int s = 0; s < SEG; s++) for (int k = 0; k < 257; k++) if (qt[s][k]) u = s; if (u < 2) return; u--;
    double tot = 0; for (int k = 0; k < 257; k++) tot += ns[u][k]; fprintf(stderr, "CHAMADAS no segundo %d: %.1f ms no total\n", u, tot / 1e6);
    for (int k = 0; k < 257; k++) if (qt[u][k]) fprintf(stderr, "CHAMADAS %3x %-26s %6u vezes  %8.2f ms  %7.1f us cada\n", k, nome(k), qt[u][k], ns[u][k] / 1e6, ns[u][k] / 1e3 / qt[u][k]); }
