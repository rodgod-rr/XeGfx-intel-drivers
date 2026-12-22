// Quantos objetos cada envio leva e quanto custa (CPU), com N texturas pequenas vivas, como no WindowServer.
//   NVMTL_SHARE_MEM=0|1 NVMTL_PROCESS_ENV=1 PLUGIN=... lista-objetos [texturas=150]
// Confere a imagem: cada textura recebe uma cor propria e e relida no fim.
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
static void eb(unsigned long long *c, unsigned long long *b, unsigned long long *us) {
    char s[4096]; size_t n = sizeof s; *c = *b = *us = 0; if (sysctlbyname("debug.xegfx_eb", s, &n, 0, 0)) return;
    sscanf(s, "calls %llu bufs %llu", c, b);
    for (NSString *k in @[@"lookup us ", @"reloc us ", @"submit us ", @"release us "]) { const char *p = strstr(s, k.UTF8String); if (p) *us += strtoull(p + k.length, 0, 10); } }
static double cpu(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e6 + u.ru_utime.tv_usec + u.ru_stime.tv_usec; }
int main(int c, char **v) { @autoreleasepool {
    const int N = c > 1 ? atoi(v[1]) : 150; id<MTLDevice> d = nil;
    const char *p = getenv("PLUGIN");
    if (p) { void *h = dlopen(p, RTLD_NOW); if (!h) { printf("%s\n", dlerror()); return 1; } }
    for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x;
    if (!d) { printf("sem UHD\n"); return 1; }
    id<MTLCommandQueue> q = [d newCommandQueue]; NSMutableArray<id<MTLTexture>> *t = [NSMutableArray array];
    for (int i = 0; i < N; i++) { MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 + (i * 37) % 700 height:64 + (i * 53) % 500 mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; td.storageMode = MTLStorageModePrivate; [t addObject:[d newTextureWithDescriptor:td]]; }
    void (^pass)(int) = ^(int i) { id<MTLCommandBuffer> cb = [q commandBuffer]; MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
        r.colorAttachments[0].texture = t[i]; r.colorAttachments[0].loadAction = MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore;
        r.colorAttachments[0].clearColor = MTLClearColorMake((i % 16) / 15.0, (i / 16 % 16) / 15.0, 1, 1); [[cb renderCommandEncoderWithDescriptor:r] endEncoding]; [cb commit]; [cb waitUntilCompleted]; };
    for (int i = 0; i < N; i++) pass(i);
    unsigned long long c0, b0, u0, c1, b1, u1; const int E = 1500; const double k0 = cpu(); eb(&c0, &b0, &u0);
    for (int i = 0; i < E; i++) @autoreleasepool { pass(i % N); }
    eb(&c1, &b1, &u1); const double k1 = cpu();
    int bad = 0; for (int i = 0; i < N; i++) { const NSUInteger w = t[i].width, h = t[i].height; id<MTLBuffer> b = [d newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
        [e copyFromTexture:t[i] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(w,h,1) toBuffer:b destinationOffset:0 destinationBytesPerRow:w*4 destinationBytesPerImage:w*h*4];
        [e endEncoding]; [cb commit]; [cb waitUntilCompleted]; const uint32_t want = 0xff0000ffu | (uint32_t)(i % 16 * 17) << 16 | (uint32_t)(i / 16 % 16 * 17) << 8, *px = b.contents;
        for (NSUInteger j = 0; j < w * h; j++) if (px[j] != want) { bad++; break; } }
    printf("%d texturas: %.0f objetos por envio (sistema todo), kernel %.0f us/envio, CPU do processo %.0f us/envio, %d texturas erradas\n", N,
        c1 > c0 ? (double)(b1 - b0) / (c1 - c0) : 0, c1 > c0 ? (double)(u1 - u0) / (c1 - c0) : 0, (k1 - k0) / E, bad);
    return bad != 0; } }
