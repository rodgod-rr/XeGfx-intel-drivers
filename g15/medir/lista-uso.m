// Lista por uso: N superficies e N buffers comuns vivos, poucos usados por quadro, como no WindowServer; confere cada cor lida.
//   NVMTL_USE_LIST=0|1|2 NVMTL_SHARE_MEM=0|1 PLUGIN=... lista-uso [N=150] [quadros=1500]
// 2 = conferencia: manda a lista completa e conta o que a curta deixaria de fora por engano (linha "use list" no nvmtl.log).
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/lista-uso.m -o out/lista-uso
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
static void eb(unsigned long long *c, unsigned long long *b, unsigned long long *us) {
    char s[4096]; size_t n = sizeof s; *c = *b = *us = 0; if (sysctlbyname("debug.xegfx_eb", s, &n, 0, 0)) return;
    sscanf(s, "calls %llu bufs %llu", c, b);
    for (NSString *k in @[@"lookup us ", @"reloc us ", @"submit us ", @"release us "]) { const char *p = strstr(s, k.UTF8String); if (p) *us += strtoull(p + k.length, 0, 10); } }
static double cpu(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e6 + u.ru_utime.tv_usec + u.ru_stime.tv_usec; }
static NSString *const src = @"#include <metal_stdlib>\nusing namespace metal; struct V { float4 p [[position]]; };\n"
 "vertex V vs(uint i [[vertex_id]]) { V o; o.p = float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); return o; }\n"
 "fragment float4 fs(V v [[stage_in]], texture2d<float> t [[texture(0)]], constant float4 &c [[buffer(0)]]) { return float4(t.read(uint2(3, 3)).rg, c.xy); }\n";
int main(int ac, char **av) { @autoreleasepool {
    const int N = ac > 1 ? atoi(av[1]) : 150, F = ac > 2 ? atoi(av[2]) : 1500; id<MTLDevice> d = nil;
    const char *p = getenv("PLUGIN"); if (p && !dlopen(p, RTLD_NOW)) { printf("%s\n", dlerror()); return 1; }
    for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x;
    if (!d) { printf("sem UHD\n"); return 1; }
    id<MTLCommandQueue> q = [d newCommandQueue]; NSError *er = nil; id<MTLLibrary> l = [d newLibraryWithSource:src options:nil error:&er];
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [l newFunctionWithName:@"vs"]; pd.fragmentFunction = [l newFunctionWithName:@"fs"];
    pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; id<MTLRenderPipelineState> ps = [d newRenderPipelineStateWithDescriptor:pd error:&er];
    if (!ps) { printf("pipeline: %s\n", er.localizedDescription.UTF8String); return 1; }
    NSMutableArray<id<MTLTexture>> *t = [NSMutableArray array]; NSMutableArray<id<MTLBuffer>> *b = [NSMutableArray array]; NSMutableArray *sf = [NSMutableArray array];
    void (^one)(int) = ^(int i) { const int w = 128 + (i * 37) % 500, h = 64 + (i * 53) % 400;
        IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{ (id)kIOSurfaceWidth:@(w), (id)kIOSurfaceHeight:@(h), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfacePixelFormat:@((uint32_t)'RGBA') });
        IOSurfaceLock(s, 0, 0); uint32_t *x = IOSurfaceGetBaseAddress(s); const size_t n = IOSurfaceGetAllocSize(s) / 4; for (size_t k = 0; k < n; k++) x[k] = 0xffff0000u | (uint32_t)(i / 16 % 16 * 17) << 8 | (uint32_t)(i % 16 * 17); IOSurfaceUnlock(s, 0, 0);
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO]; td.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> tx = [d newTextureWithDescriptor:td iosurface:s plane:0]; id<MTLBuffer> bf = [d newBufferWithLength:65536 + (i % 7) * 40000 options:MTLResourceStorageModeShared];
        float *f = bf.contents; f[0] = (i % 16) / 15.0f; f[1] = (i / 16 % 16) / 15.0f;
        if ((int)t.count <= i) { [t addObject:tx]; [b addObject:bf]; [sf addObject:(__bridge id)s]; } else { t[i] = tx; b[i] = bf; sf[i] = (__bridge id)s; }
        CFRelease(s); };
    for (int i = 0; i < N; i++) one(i);
    enum { K = 6, R = 3 }; id<MTLTexture> rt[R]; id<MTLBuffer> out[R]; id<MTLCommandBuffer> cbs[R] = { nil }; int used[R][K];
    for (int r = 0; r < R; r++) { MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:K * 64 height:64 mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate; rt[r] = [d newTextureWithDescriptor:td]; out[r] = [d newBufferWithLength:K * 64 * 4 * 64 options:0]; }
    unsigned long long c0, b0, u0, c1, b1, u1; int bad = 0; srandom(7); eb(&c0, &b0, &u0); const double k0 = cpu();
    for (int f = 0; f < F + R; f++) @autoreleasepool { const int r = f % R;
        if (cbs[r]) { [cbs[r] waitUntilCompleted]; if (cbs[r].error) bad++; const uint32_t *x = out[r].contents;
            for (int k = 0; k < K; k++) { const uint32_t i = used[r][k], g = i % 16 * 17, h = i / 16 % 16 * 17; if (x[32 * K * 64 + k * 64 + 32] != (g | h << 8 | g << 16 | h << 24)) bad++; } }
        cbs[r] = nil; if (f >= F) continue;
        if (f % 3 == 0) one((int)(random() % N));   // o app troca uma superficie e um buffer; os velhos morrem com quadros em voo
        id<MTLCommandBuffer> cb = [q commandBufferWithUnretainedReferences]; MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new];
        rp.colorAttachments[0].texture = rt[r]; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp]; [e setRenderPipelineState:ps];
        for (int k = 0; k < K; k++) { const int i = used[r][k] = (int)(random() % N); [e setScissorRect:(MTLScissorRect){ k * 64, 0, 64, 64 }];
            [e setFragmentTexture:t[i] atIndex:0]; [e setFragmentBuffer:b[i] offset:0 atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; }
        [e endEncoding]; id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
        [bl copyFromTexture:rt[r] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(K*64,64,1) toBuffer:out[r] destinationOffset:0 destinationBytesPerRow:K*256 destinationBytesPerImage:0];
        [bl endEncoding]; [cb commit]; cbs[r] = cb; }
    const double k1 = cpu(); eb(&c1, &b1, &u1);
    printf("%d+%d recursos: %.0f objetos/envio (sistema todo), kernel %.0f us/envio, CPU do processo %.0f us/quadro, %d cores erradas de %d\n", N, N,
        c1 > c0 ? (double)(b1 - b0) / (c1 - c0) : 0, c1 > c0 ? (double)(u1 - u0) / (c1 - c0) : 0, (k1 - k0) / F, bad, F * K);
    return bad != 0; } }
