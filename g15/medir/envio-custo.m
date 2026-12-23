// Quanto custa um envio pequeno a GPU, do commit ao fim: CPU do processo por envio, com o resultado conferido. Um fio, ou
// varios ao mesmo tempo (cada um com a sua fila), para as travas reaproveitadas serem disputadas.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/envio-custo.m -o out/envio-custo
//   NVMTL_PROCESS_ENV=1 NVMTL_WAIT_FAST=0|1 PLUGIN=<binario> out/envio-custo <envios por fio> [fios=1]
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/resource.h>
static id<MTLDevice> D; static int N; static _Atomic long erros;
static double cpu(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e6 + u.ru_utime.tv_usec + u.ru_stime.tv_usec; }
static void *fio(void *a) { @autoreleasepool {
    const int n = (int)(intptr_t)a; id<MTLCommandQueue> q = [D newCommandQueue]; id<MTLBuffer> b = [D newBufferWithLength:4096 options:MTLResourceStorageModeShared]; volatile unsigned char *m = b.contents;
    for (int i = 0; i < n; i++) @autoreleasepool { const uint8_t k = (uint8_t)(i * 7 + 1);
        id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e fillBuffer:b range:NSMakeRange(0, 4096) value:k]; [e endEncoding]; [cb commit]; [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted || m[0] != k || m[4095] != k) erros++; } } return 0; }
int main(int c, char **v) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) { puts("sem Intel"); return 1; }
    N = c > 1 ? atoi(v[1]) : 4000; const int f = c > 2 ? atoi(v[2]) : 1; fio((void *)(intptr_t)300);
    const double c0 = cpu(); pthread_t t[16]; for (int i = 0; i < f && i < 16; i++) pthread_create(&t[i], 0, fio, (void *)(intptr_t)N); for (int i = 0; i < f && i < 16; i++) pthread_join(t[i], 0);
    printf("%d envios em %d fio(s): %.1f us de CPU por envio, %ld errados\n", N * f, f, (cpu() - c0) / ((double)N * f), (long)erros); return erros != 0; } }
