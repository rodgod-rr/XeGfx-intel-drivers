// Compressao de cor (CCS) ligada e desligada em cenas diferentes, com a soma dos pixels no fim: a imagem tem de ser a mesma.
//   NVMTL_CCS=0|1 PLUGIN=... compressao      (NVMTL_PROCESS_ENV=1 para o plugin aceitar a variavel)
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation g15/medir/compressao.m -o out/compressao
#import <Metal/Metal.h>
#include <dlfcn.h>
static id<MTLDevice> d; static id<MTLCommandQueue> q;
static NSString *const S = @"#include <metal_stdlib>\nusing namespace metal; struct O { float4 p [[position]]; float2 t; };"
 "vertex O v(uint i [[vertex_id]], constant float4 &r [[buffer(0)]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4(mix(r.xy, r.zw, c), 0, 1); o.t = c; return o; }"
 "fragment float4 cor(O o [[stage_in]], constant float4 &c [[buffer(0)]]) { return c; }"
 "fragment float4 img(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear, mip_filter::linear); return t.sample(s, o.t); }"
 "fragment float4 des(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear); float2 e = 1.5 / float2(t.get_width(), t.get_height()); float4 a = 0; for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) a += t.sample(s, o.t + e * float2(x, y)); return a / 25; }";
static id<MTLRenderPipelineState> pso(id<MTLLibrary> l, NSString *f, MTLPixelFormat pf, BOOL mis) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; NSError *e;
    p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:f]; p.colorAttachments[0].pixelFormat = pf;
    if (mis) { p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; }
    id r = [d newRenderPipelineStateWithDescriptor:p error:&e]; if (!r) { printf("%s\n", e.description.UTF8String); exit(1); } return r; }
static id<MTLTexture> tex(MTLPixelFormat pf, int w, int h, BOOL mips) { MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pf width:w height:h mipmapped:mips];
    t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; t.storageMode = MTLStorageModePrivate; return [d newTextureWithDescriptor:t]; }
static id<MTLRenderCommandEncoder> pass(id<MTLCommandBuffer> c, id<MTLTexture> t, BOOL limpa) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new]; r.colorAttachments[0].texture = t;
    r.colorAttachments[0].loadAction = limpa ? MTLLoadActionClear : MTLLoadActionLoad; r.colorAttachments[0].clearColor = MTLClearColorMake(.9, .9, .95, 1); r.colorAttachments[0].storeAction = MTLStoreActionStore; return [c renderCommandEncoderWithDescriptor:r]; }
static void quad(id<MTLRenderCommandEncoder> e, float a, float b, float c, float f) { float r[4] = { a, b, c, f }; [e setVertexBytes:r length:16 atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; }
static unsigned long long soma(id<MTLTexture> t, int bpp) { const NSUInteger w = t.width, h = t.height; id<MTLBuffer> b = [d newBufferWithLength:w * h * bpp options:0]; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(w,h,1) toBuffer:b destinationOffset:0 destinationBytesPerRow:w*bpp destinationBytesPerImage:0]; [e endEncoding]; [c commit]; [c waitUntilCompleted];
    unsigned long long s = 1469598103934665603ull; const unsigned char *p = b.contents; for (NSUInteger i = 0; i < w * h * bpp; i++) s = (s ^ p[i]) * 1099511628211ull; return s; }
static void mede(const char *n, id<MTLTexture> alvo, int bpp, void (^f)(id<MTLCommandBuffer>)) { double t[15]; for (int i = 0; i < 15; i++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer]; f(c); [c commit]; [c waitUntilCompleted]; t[i] = (c.GPUEndTime - c.GPUStartTime) * 1e3; if (c.error) printf("ERRO %s\n", c.error.description.UTF8String); }
    qsort_b(t, 15, sizeof *t, ^(const void *a, const void *b) { return *(double *)a < *(double *)b ? -1 : 1; }); printf("%-34s %7.2f %7.2f ms  soma %016llx\n", n, t[0], t[7], soma(alvo, bpp)); }
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW)) { puts(dlerror()); return 1; }
    for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; q = [d newCommandQueue]; NSError *er; id<MTLLibrary> l = [d newLibraryWithSource:S options:nil error:&er]; if (!l) { puts(er.description.UTF8String); return 1; }
    const MTLPixelFormat B = MTLPixelFormatBGRA8Unorm; id cor = pso(l, @"cor", B, NO), corM = pso(l, @"cor", B, YES), img = pso(l, @"img", B, NO), imgM = pso(l, @"img", B, YES), des = pso(l, @"des", B, NO), r8 = pso(l, @"img", MTLPixelFormatR8Unorm, NO), srgb = pso(l, @"img", MTLPixelFormatBGRA8Unorm_sRGB, NO);
    id<MTLTexture> ui = tex(B, 3840, 2160, YES), a4 = tex(B, 3840, 2160, NO), hd = tex(B, 1920, 1080, NO), m8 = tex(MTLPixelFormatR8Unorm, 3840, 2160, NO), at = tex(B, 4096, 4096, NO); static const float c1[4] = { .2, .3, .4, 1 }, c2[4] = { .1, .1, .1, .3 };
    void (^janela)(id<MTLRenderCommandEncoder>) = ^(id<MTLRenderCommandEncoder> e) { [e setRenderPipelineState:cor]; for (int i = 0; i < 40; i++) { float c[4] = { i / 40.0f, .5, 1 - i / 40.0f, 1 }; [e setFragmentBytes:c length:16 atIndex:0]; const float x = -1 + (i % 8) * .25f, y = -1 + (i / 8) * .4f; quad(e, x, y, x + .2f, y + .3f); } };
    { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLRenderCommandEncoder> e = pass(c, ui, YES); janela(e); [e endEncoding]; e = pass(c, at, YES); janela(e); [e endEncoding]; id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b generateMipmapsForTexture:ui]; [b endEncoding]; [c commit]; [c waitUntilCompleted]; }
    mede("so limpar 4K", a4, 4, ^(id<MTLCommandBuffer> c) { [pass(c, a4, YES) endEncoding]; });
    mede("limpar 4K + 40 blocos", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, a4, YES); janela(e); [e endEncoding]; });
    mede("8 camadas chapadas 4K, opacas", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, a4, YES); [e setRenderPipelineState:cor]; [e setFragmentBytes:c1 length:16 atIndex:0]; for (int i = 0; i < 8; i++) quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("8 camadas chapadas 4K, mistura", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, a4, YES); [e setRenderPipelineState:corM]; [e setFragmentBytes:c2 length:16 atIndex:0]; for (int i = 0; i < 8; i++) quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("imagem 4K em 4K", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, a4, YES); [e setRenderPipelineState:img]; [e setFragmentTexture:ui atIndex:0]; quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("4 imagens 4K com mistura", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, a4, YES); [e setRenderPipelineState:imgM]; [e setFragmentTexture:ui atIndex:0]; for (int i = 0; i < 4; i++) quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("4K reduzida para 1080p", hd, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, hd, YES); [e setRenderPipelineState:img]; [e setFragmentTexture:a4 atIndex:0]; quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("desfoque 25 leituras em 1080p", hd, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, hd, YES); [e setRenderPipelineState:des]; [e setFragmentTexture:at atIndex:0]; quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("4K em R8 (mascara)", m8, 1, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, m8, YES); [e setRenderPipelineState:r8]; [e setFragmentTexture:ui atIndex:0]; quad(e, -1, -1, 1, 1); [e endEncoding]; });
    mede("mipmaps de 4K", ui, 4, ^(id<MTLCommandBuffer> c) { id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b generateMipmapsForTexture:ui]; [b endEncoding]; });
    mede("copia 4K para 4K", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:ui sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(3840,2160,1) toTexture:a4 destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)]; [b endEncoding]; });
    // a mesma memoria vista em sRGB: escreve por uma vista e le pela outra
    id<MTLTexture> vs = [a4 newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB]; if (!vs) printf("vista sRGB recusada\n");
    else mede("escreve por vista sRGB", a4, 4, ^(id<MTLCommandBuffer> c) { id<MTLRenderCommandEncoder> e = pass(c, vs, YES); [e setRenderPipelineState:srgb]; [e setFragmentTexture:at atIndex:0]; quad(e, -1, -1, 1, 1); [e endEncoding]; });
} return 0; }
