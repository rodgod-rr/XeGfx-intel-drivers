// Host keep: a textura guardada nunca pode mostrar conteudo antigo nem de outra superficie, e tem de soltar a superficie.
//   clang -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/guardar.m -o out/guardar
//   NVMTL_PROCESS_ENV=1 NVMTL_HOST_KEEP=1 PLUGIN=<binario compilado a parte> out/guardar [voltas=1500]
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <pthread.h>
static id<MTLDevice> D; static _Atomic long erros, copias, desenhos;
static IOSurfaceRef nova(int w, int h) { return IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth: @(w), (id)kIOSurfaceHeight: @(h), (id)kIOSurfaceBytesPerElement: @4,
    (id)kIOSurfaceBytesPerRow: @((w * 4 + 255) & ~255), (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')}); }
static id<MTLTexture> embrulha(IOSurfaceRef s) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:IOSurfaceGetWidth(s) height:IOSurfaceGetHeight(s) mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; d.storageMode = MTLStorageModeManaged; return [D newTextureWithDescriptor:d iosurface:s plane:0]; }
static void *fio(void *a) { @autoreleasepool {
    unsigned r = (unsigned)(uintptr_t)a * 977 + 5; const int voltas = atoi(getenv("VOLTAS") ?: "1500"); enum { N = 30 };   // mais que as 24 guardadas
    id<MTLCommandQueue> q = [D newCommandQueue]; IOSurfaceRef s[N]; int lado[N][2]; id<MTLBuffer> b = [D newBufferWithLength:512 * 4 * 512 options:MTLResourceStorageModeShared];
    for (int i = 0; i < N; i++) { lado[i][0] = 64 + rand_r(&r) % 400; lado[i][1] = 64 + rand_r(&r) % 400; s[i] = nova(lado[i][0], lado[i][1]); }
    for (int v = 0; v < voltas; v++) @autoreleasepool { const int i = rand_r(&r) % (v & 64 ? N : 6), w = lado[i][0], h = lado[i][1]; const uint32_t cor = 0xff000000u | (uint32_t)rand_r(&r) * 7u;
        if (v % 3) {   // a CPU escreve, a GPU le pelo embrulho novo
            IOSurfaceLock(s[i], 0, NULL); uint8_t *p = IOSurfaceGetBaseAddress(s[i]); const size_t l = IOSurfaceGetBytesPerRow(s[i]); memset_pattern4(p, &cor, l * h); IOSurfaceUnlock(s[i], 0, NULL);
            id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; const NSUInteger row = (w * 4 + 255) & ~255;
            [e copyFromTexture:embrulha(s[i]) sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1) toBuffer:b destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:row * h];
            [e endEncoding]; [c commit]; [c waitUntilCompleted]; const uint8_t *g = b.contents; copias++;
            for (int y = 0; y < h; y += 7) for (int x = 0; x < w; x += 5) if (((const uint32_t *)(g + y * row))[x] != cor) { erros++; y = h; break; }
        } else {        // a GPU desenha pelo embrulho, a CPU le a superficie
            MTLRenderPassDescriptor *pd = [MTLRenderPassDescriptor new]; pd.colorAttachments[0].texture = embrulha(s[i]); pd.colorAttachments[0].loadAction = MTLLoadActionClear; pd.colorAttachments[0].storeAction = MTLStoreActionStore;
            pd.colorAttachments[0].clearColor = MTLClearColorMake(((cor >> 16) & 255) / 255.0, ((cor >> 8) & 255) / 255.0, (cor & 255) / 255.0, 1);
            id<MTLCommandBuffer> c = [q commandBuffer]; [[c renderCommandEncoderWithDescriptor:pd] endEncoding]; [c commit]; [c waitUntilCompleted]; desenhos++;
            IOSurfaceLock(s[i], kIOSurfaceLockReadOnly, NULL); const uint8_t *p = IOSurfaceGetBaseAddress(s[i]); const size_t l = IOSurfaceGetBytesPerRow(s[i]);
            for (int y = 0; y < h; y += 7) for (int x = 0; x < w; x += 5) if (((const uint32_t *)(p + y * l))[x] != cor) { erros++; y = h; break; }
            IOSurfaceUnlock(s[i], kIOSurfaceLockReadOnly, NULL); }
        if (rand_r(&r) % 9 == 0) { CFRelease(s[i]); lado[i][0] = 64 + rand_r(&r) % 400; lado[i][1] = 64 + rand_r(&r) % 400; s[i] = nova(lado[i][0], lado[i][1]); }   // janela que muda de tamanho
    }
    long presas = 0; for (int k = 0; k < 40; k++) { presas = 0; for (int i = 0; i < N; i++) presas += CFGetRetainCount(s[i]) > 1; if (!presas) break; usleep(100000); }
    if (presas) { erros++; printf("ERRO: %ld superficies ainda presas depois de 4 s\n", presas); }
    for (int i = 0; i < N; i++) CFRelease(s[i]); } return NULL; }
// Um embrulho so de leitura (ou de uso desconhecido) guardado nao pode engolir o que um kernel grava pelo embrulho seguinte (23/12).
static void grava(void) { @autoreleasepool { NSError *er = nil;
    id<MTLLibrary> l = [D newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; kernel void k(texture2d<float,access::write> t [[texture(0)]], constant float &v [[buffer(0)]], uint2 p [[thread_position_in_grid]]) { t.write(float4(v), p); }" options:nil error:&er];
    id<MTLComputePipelineState> ps = l ? [D newComputePipelineStateWithFunction:[l newFunctionWithName:@"k"] error:&er] : nil; if (!ps) { erros++; printf("ERRO: sem o kernel de gravacao: %s\n", er.description.UTF8String); return; }
    id<MTLCommandQueue> q = [D newCommandQueue]; const MTLTextureUsage le = MTLTextureUsageShaderRead, grv = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    const MTLTextureUsage par[][2] = { { grv, grv }, { le, grv }, { le, 0 }, { 0, 0 }, { 0, grv }, { MTLTextureUsageRenderTarget, grv }, { grv, le } };
    for (unsigned n = 0; n < sizeof par / sizeof *par; n++) for (int vivo = 0; vivo < 2; vivo++) @autoreleasepool {
        IOSurfaceRef s = nova(256, 256); NSMutableArray *seg = [NSMutableArray new]; id<MTLTexture> (^emb)(MTLTextureUsage) = ^id<MTLTexture>(MTLTextureUsage u) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:256 height:256 mipmapped:NO]; d.usage = u; d.storageMode = MTLStorageModeShared; return [D newTextureWithDescriptor:d iosurface:s plane:0]; };
        for (int k = 0; k < 2; k++) { @autoreleasepool { id<MTLTexture> t = emb(par[n][k]); if (vivo) [seg addObject:t]; if (par[n][k] && !(par[n][k] & MTLTextureUsageShaderWrite)) continue;
            const float val = k ? 0.2f : 1; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLComputeCommandEncoder> e = [c computeCommandEncoder]; [e setComputePipelineState:ps]; [e setTexture:t atIndex:0]; [e setBytes:&val length:4 atIndex:0];
            [e dispatchThreads:MTLSizeMake(256, 256, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)]; [e endEncoding]; [c commit]; [c waitUntilCompleted]; }
            IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL); const uint32_t p = ((uint32_t *)IOSurfaceGetBaseAddress(s))[256 * 100 + 77], quer = k ? (par[n][1] && !(par[n][1] & MTLTextureUsageShaderWrite) ? 0xffffffffu : 0x33333333u) : 0xffffffffu; IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
            if (p != quer) { erros++; printf("ERRO: gravacao perdida, usos %lu depois de %lu%s: %08x em vez de %08x\n", (unsigned long)par[n][k], (unsigned long)par[n][0], vivo ? " (o primeiro ainda vivo)" : "", p, quer); } }
        CFRelease(s); } } }
int main(int c, char **v) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; } if (c > 1) setenv("VOLTAS", v[1], 1);
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) { puts("sem Intel"); return 1; }
    grava(); const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); pthread_t t[3]; for (uintptr_t i = 0; i < 3; i++) pthread_create(&t[i], 0, fio, (void *)(i + 1)); for (int i = 0; i < 3; i++) pthread_join(t[i], 0);
    printf("%s: %ld leituras, %ld desenhos, %ld erros, %.1f s, CPU %.2f s\n", erros ? "FALHOU" : "tudo certo", (long)copias, (long)desenhos, (long)erros, (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0) / 1e9, clock() / (double)CLOCKS_PER_SEC); return erros != 0; } }
