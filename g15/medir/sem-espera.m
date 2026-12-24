// A espera da GPU dentro do -commit dos apps (surf || _xeKinds & 4, NVMTLObjects.m): quanto custa e o que muda sem ela. So no programa carregado.
//   clang -fobjc-arc -O1 -dynamiclib -framework Foundation -framework Metal g15/medir/sem-espera.m -o out/sem-espera.dylib
//   DYLD_INSERT_LIBRARIES=out/sem-espera.dylib [PULA=1] out/zoom-passos 2     PULA=1: o commit volta sem esperar (pode mostrar desenho pela metade)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
static void (*velho)(id, SEL); static int pula; static double tot, ini, gpu, dep, maior; static int n, semgpu;
static double agora(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
static void novo(id<MTLCommandBuffer> self, SEL s) { Dl_info i; void *r = __builtin_return_address(0);
    const int nosso = dladdr(r, &i) && i.dli_sname && strstr(i.dli_sname, "commit") && strstr(i.dli_fname, "NVMTLDriver");
    if (!nosso) { velho(self, s); return; }
    if (pula) { @synchronized (NSProcessInfo.processInfo) { n++; } return; }
    const double a = agora(); velho(self, s); const double b = agora(), g0 = self.GPUStartTime * 1e3, g1 = self.GPUEndTime * 1e3;
    @synchronized (NSProcessInfo.processInfo) { n++; tot += b - a; if (b - a > maior) maior = b - a; if (g1 > g0 && g0 > 0) { ini += g0 - a; gpu += g1 - g0; dep += b - g1; } else semgpu++; } }
// PULA=2: pula tambem o -waitUntilScheduled do Core Animation (no Intel ele so volta depois da GPU, NVMTLEventSync.m _scheduleAfterPublish)
static void (*velhoS)(id, SEL); static int ns; static double totS;
static void novoS(id<MTLCommandBuffer> self, SEL s) { if (pula == 2) { @synchronized (NSProcessInfo.processInfo) { ns++; } return; }
    const double a = agora(); velhoS(self, s); const double b = agora(); @synchronized (NSProcessInfo.processInfo) { ns++; totS += b - a; } }
__attribute__((destructor)) static void d(void) { fprintf(stderr, "ENTREGUE %d esperas%s | media %.1f ms\n", ns, pula == 2 ? " PULADAS" : "", totS / MAX(1, ns)); }
__attribute__((constructor)) static void c(void) { pula = getenv("PULA") ? atoi(getenv("PULA")) : 0;
    [NSThread detachNewThreadWithBlock:^{ Class k; while (!(k = objc_getClass("XeMTLCommandBuffer"))) usleep(5000); Method m = class_getInstanceMethod(k, @selector(waitUntilCompleted)); velho = (void *)method_getImplementation(m); method_setImplementation(m, (IMP)novo);
        Method e = class_getInstanceMethod(k, @selector(waitUntilScheduled)); velhoS = (void *)method_getImplementation(e); method_setImplementation(e, (IMP)novoS); }];
    atexit_b(^{ const int k = MAX(1, n - semgpu); fprintf(stderr, "ESPERA %d no commit%s | media %.1f ms, maior %.1f | ate a GPU comecar %.1f, GPU desenhando %.1f, do fim ao aviso %.1f ms (%d sem tempos)\n", n, pula ? " PULADAS" : "", tot / MAX(1, n), maior, ini / k, gpu / k, dep / k, semgpu); }); }
