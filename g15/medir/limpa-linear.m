// limpa-linear [cores] : limpa janelas lineares sem desenhar nada e confere a imagem. Imprime uma linha por caso com a soma; rode com NVMTL_FAST_CLEAR=0 e sem, as saidas tem de ser iguais.
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
static uint64_t soma(const void *p, size_t n) { const uint8_t *b = p; uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }
static id<MTLDevice> D; static id<MTLCommandQueue> Q; static int erros;
static IOSurfaceRef faz(int w, int h, int bpp, int sobra) { return IOSurfaceCreate((__bridge CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h), (id)kIOSurfaceBytesPerElement: @(bpp), (id)kIOSurfaceBytesPerRow: @(((w * bpp + 63) & ~63) + sobra) }); }
static void suja(IOSurfaceRef s) { IOSurfaceLock(s, 0, 0); uint8_t *b = IOSurfaceGetBaseAddress(s); size_t n = IOSurfaceGetAllocSize(s); for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i * 167 + (i >> 8) * 13 + 5); IOSurfaceUnlock(s, 0, 0); }
static id<MTLTexture> tex(IOSurfaceRef s, MTLPixelFormat f) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:IOSurfaceGetWidth(s) height:IOSurfaceGetHeight(s) mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView; d.storageMode = MTLStorageModeShared; return [D newTextureWithDescriptor:d iosurface:s plane:0]; }
static void limpa(id<MTLCommandBuffer> cb, id<MTLTexture> t, MTLClearColor c) { MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor]; p.colorAttachments[0].texture = t; p.colorAttachments[0].loadAction = MTLLoadActionClear; p.colorAttachments[0].storeAction = MTLStoreActionStore; p.colorAttachments[0].clearColor = c; [[cb renderCommandEncoderWithDescriptor:p] endEncoding]; }
static double rnd(void) { return drand48(); }
int main(int ac, char **av) { @autoreleasepool {
    const char *pl = getenv("PLUGIN"); if (pl) dlopen(pl, RTLD_NOW);
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name rangeOfString:@"Intel"].location != NSNotFound || d.lowPower) D = d;
    Q = [D newCommandQueue]; const int nc = ac > 1 ? atoi(av[1]) : 400; srand48(7);
    struct { MTLPixelFormat f; int bpp; const char *n; } F[] = { { MTLPixelFormatBGRA8Unorm, 4, "BGRA8" }, { MTLPixelFormatRGBA8Unorm, 4, "RGBA8" }, { MTLPixelFormatBGRA8Unorm_sRGB, 4, "BGRA8s" }, { MTLPixelFormatRGB10A2Unorm, 4, "RGB10" }, { MTLPixelFormatBGR10A2Unorm, 4, "BGR10" }, { MTLPixelFormatRGBA16Float, 8, "RGBA16F" }, { MTLPixelFormatR8Unorm, 1, "R8" } };
    int T[][3] = { { 256, 128, 0 }, { 301, 199, 64 }, { 1023, 77, 192 }, { 1, 40000 / 4, 0 }, { 2559, 1601, 4096 }, { 130, 300, 256 } };
    for (int f = 0; f < 7; f++) for (int k = 0; k < 6; k++) { IOSurfaceRef s = faz(T[k][0], T[k][1], F[f].bpp, T[k][2]); if (!s) { printf("%s sem superficie\n", F[f].n); continue; }
        id<MTLTexture> t = tex(s, F[f].f); if (!t) { printf("%s %dx%d sem textura\n", F[f].n, T[k][0], T[k][1]); continue; }
        uint64_t h = 0; for (int i = 0; i < 4; i++) { suja(s); MTLClearColor c = MTLClearColorMake(i == 1 ? 1.5 : rnd(), i == 2 ? -.3 : rnd(), i == 3 ? .1 : rnd(), i == 0 ? 1 : rnd());
            id<MTLCommandBuffer> cb = [Q commandBuffer]; limpa(cb, t, c); [cb commit]; [cb waitUntilCompleted]; if (cb.error) { erros++; printf("erro\n"); }
            IOSurfaceLock(s, kIOSurfaceLockReadOnly, 0); const uint8_t *b = IOSurfaceGetBaseAddress(s); const size_t row = IOSurfaceGetBytesPerRow(s), n = IOSurfaceGetAllocSize(s), w = (size_t)T[k][0] * F[f].bpp; h = h * 31 + soma(b, n);
            for (size_t j = 0; j < n; j++) { const size_t y = j / row, x = j % row; const int dentro = y < (size_t)T[k][1] && x < w; if (!dentro && b[j] != (uint8_t)(j * 167 + (j >> 8) * 13 + 5)) { erros++; printf("SOBRA MEXIDA %s %dx%d byte %zu\n", F[f].n, T[k][0], T[k][1], j); break; } if (dentro && b[j] != b[x % F[f].bpp]) { erros++; printf("PONTO DIFERENTE %s %dx%d em %zu,%zu\n", F[f].n, T[k][0], T[k][1], x, y); break; } }
            IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, 0); }
        printf("%s %dx%d +%d %016llx\n", F[f].n, T[k][0], T[k][1], T[k][2], h); CFRelease(s); }
    // muitas cores, as metades tambem
    for (int f = 0; f < 2; f++) { IOSurfaceRef s = faz(256, 128, 4, 0); id<MTLTexture> t = tex(s, F[f].f); uint64_t h = 0; for (int i = 0; i < nc; i++) { double v[4]; for (int j = 0; j < 4; j++) v[j] = i % 2 ? rnd() : ((int)(rnd() * 255) + .5 + (rnd() - .5) * 2e-4) / 255;
            id<MTLCommandBuffer> cb = [Q commandBuffer]; limpa(cb, t, MTLClearColorMake(v[0], v[1], v[2], v[3])); [cb commit]; [cb waitUntilCompleted]; IOSurfaceLock(s, kIOSurfaceLockReadOnly, 0); h = h * 31 + soma(IOSurfaceGetBaseAddress(s), 64) + soma((char *)IOSurfaceGetBaseAddress(s) + 255 * 4 + 127 * IOSurfaceGetBytesPerRow(s), 4); IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, 0); }
        printf("%d cores %s %016llx\n", nc, F[f].n, h); CFRelease(s); }
    // no meio de outras coisas do mesmo envio: limpa, copia para fora, limpa de novo por outra vista, copia
    { IOSurfaceRef s = faz(640, 480, 4, 128); id<MTLTexture> t = tex(s, MTLPixelFormatBGRA8Unorm), v = [t newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB]; id<MTLBuffer> b = [D newBufferWithLength:640 * 480 * 4 * 3 options:MTLResourceStorageModeShared]; uint64_t h = 0;
      for (int i = 0; i < 20; i++) { id<MTLCommandBuffer> cb = [Q commandBuffer]; for (int j = 0; j < 3; j++) { limpa(cb, j == 1 ? v : t, MTLClearColorMake(rnd(), rnd(), rnd(), rnd())); id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(640, 480, 1) toBuffer:b destinationOffset:640 * 480 * 4 * j destinationBytesPerRow:640 * 4 destinationBytesPerImage:0]; [e endEncoding]; }
        [cb commit]; [cb waitUntilCompleted]; h = h * 31 + soma(b.contents, b.length); const uint32_t *p = b.contents; for (int j = 0; j < 3; j++) for (int k = 1; k < 640 * 480; k++) if (p[j * 640 * 480 + k] != p[j * 640 * 480]) { erros++; printf("MISTURA no envio %d parte %d ponto %d\n", i, j, k); break; } }
      printf("no meio do envio %016llx\n", h); }
    printf("erros %d\n", erros); } return erros != 0; }
