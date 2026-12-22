// VTPixelTransferSession por Metal, uma sessao nova a cada quadro como o Discord faz: tempo por quadro e imagem (soma).
//   transfere [quadros=40] [sessao nova a cada quadro=1] [threads=1: T conversoes 420v->BGRA iguais ao mesmo tempo]
#import <Foundation/Foundation.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#import <sys/resource.h>
#include <dlfcn.h>
static CVPixelBufferRef pb(int w, int h, OSType f) { CVPixelBufferRef p = NULL; CVPixelBufferCreate(NULL, w, h, f, (__bridge CFDictionaryRef)@{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{}, (id)kCVPixelBufferMetalCompatibilityKey: @YES }, &p); return p; }
static double agora(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
int main(int ac, char **av) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW)) { puts(dlerror()); return 1; } const int n = ac > 1 ? atoi(av[1]) : 40, nova = ac > 2 ? atoi(av[2]) : 1, nt = ac > 3 ? atoi(av[3]) : 1;
  if (nt > 1) { const double t0 = agora(); struct rusage u; dispatch_apply(nt, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^(size_t i) { VTPixelTransferSessionRef s; VTPixelTransferSessionCreate(NULL, &s); VTSessionSetProperty(s, CFSTR("EnableGPUAcceleratedTransfer"), kCFBooleanTrue); VTSessionSetProperty(s, CFSTR("EnableHardwareAcceleratedTransfer"), kCFBooleanTrue);
      CVPixelBufferRef a = pb(1920, 1080, '420v'), b = pb(1280, 720, 'BGRA'); for (int k = 0; k < n; k++) VTPixelTransferSessionTransferImage(s, a, b); });
    getrusage(RUSAGE_SELF, &u); printf("%d threads: %.0f ms, CPU %.0f ms\n", nt, agora() - t0, u.ru_utime.tv_sec * 1e3 + u.ru_utime.tv_usec / 1e3); return 0; }
  const struct { OSType a, b; const char *n; } par[] = { { '420v', 'BGRA', "420v->BGRA" }, { 'BGRA', '420v', "BGRA->420v" }, { '420v', '420v', "420v->420v" }, { 'x420', 'BGRA', "x420->BGRA" } };
  for (int k = 0; k < 4; k++) @autoreleasepool { CVPixelBufferRef a = pb(1920, 1080, par[k].a), b = pb(1280, 720, par[k].b); CVPixelBufferLockBaseAddress(a, 0);
    for (size_t p = 0; p < MAX((size_t)1, CVPixelBufferGetPlaneCount(a)); p++) { const BOOL pl = CVPixelBufferIsPlanar(a); uint8_t *m = pl ? CVPixelBufferGetBaseAddressOfPlane(a, p) : CVPixelBufferGetBaseAddress(a); const size_t t = pl ? CVPixelBufferGetBytesPerRowOfPlane(a, p) * CVPixelBufferGetHeightOfPlane(a, p) : CVPixelBufferGetBytesPerRow(a) * 1080; for (size_t i = 0; i < t; i++) m[i] = 40 + (i / 97) % 150; } CVPixelBufferUnlockBaseAddress(a, 0);
    VTPixelTransferSessionRef s = NULL; double prim = 0, resto = 0, pior = 0; int e = 0;
    for (int i = 0; i < n; i++) { const double t = agora(); if (!s) { VTPixelTransferSessionCreate(NULL, &s); VTSessionSetProperty(s, CFSTR("EnableGPUAcceleratedTransfer"), kCFBooleanTrue); VTSessionSetProperty(s, CFSTR("EnableHardwareAcceleratedTransfer"), kCFBooleanTrue); } e |= VTPixelTransferSessionTransferImage(s, a, b);
      if (nova) { VTPixelTransferSessionInvalidate(s); CFRelease(s); s = NULL; } const double x = agora() - t; if (!i) prim = x; else { resto += x; pior = MAX(pior, x); } }
    uint64_t soma = 0; CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly); for (size_t p = 0; p < MAX((size_t)1, CVPixelBufferGetPlaneCount(b)); p++) { const BOOL pl = CVPixelBufferIsPlanar(b); const uint8_t *m = pl ? CVPixelBufferGetBaseAddressOfPlane(b, p) : CVPixelBufferGetBaseAddress(b); const size_t bpr = pl ? CVPixelBufferGetBytesPerRowOfPlane(b, p) : CVPixelBufferGetBytesPerRow(b), h = pl ? CVPixelBufferGetHeightOfPlane(b, p) : 720, w = pl ? 1280 : 5120; for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) soma = soma * 31 + m[y * bpr + x]; } CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
    printf("%-11s soma %016llx erro %d 1o %.1f ms, demais %.2f ms (pior %.1f)\n", par[k].n, soma, e, prim, resto / (n - 1), pior); CVPixelBufferRelease(a); CVPixelBufferRelease(b); }
} return 0; }
