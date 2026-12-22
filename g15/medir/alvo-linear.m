// O desvio do alvo linear para uma imagem comum (NVMTL_LINEAR_SHADOW) tem de dar a MESMA imagem. Cada cena desenha numa IOSurface e
// imprime a soma dos bytes (saida) e o tempo de GPU (erro). Rode com e sem a chave e compare. NVMTL_NO_FBFETCH=1 imita o WindowServer:
//   NVMTL_PROCESS_ENV=1 NVMTL_NO_FBFETCH=1 [NVMTL_LINEAR_SHADOW=1] [NVMTL_SELF_LIVE=1] [PLUGIN=<binario compilado a parte>] out/alvo-linear
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/alvo-linear.m -o out/alvo-linear
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
static id<MTLDevice> dev; enum { W = 1339, H = 851 };
static IOSurfaceRef surf(void) { size_t bpr = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, W * 4);
  return IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(bpr), (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')}); }
static id<MTLTexture> tex(IOSurfaceRef s, MTLPixelFormat f) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:W height:H mipmapped:NO];
  d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; return [dev newTextureWithDescriptor:d iosurface:s plane:0]; }
static uint64_t soma(IOSurfaceRef s) { IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL); const uint8_t *p = IOSurfaceGetBaseAddress(s); size_t b = IOSurfaceGetBytesPerRow(s); uint64_t h = 14695981039346656037ull;
  for (int y = 0; y < H; y++) for (int x = 0; x < W * 4; x++) h = (h ^ p[y * b + x]) * 1099511628211ull; IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL); return h; }
int main(void) { @autoreleasepool { setvbuf(stdout, NULL, _IOLBF, 0);
  if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; id<MTLCommandQueue> q = [dev newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct O { float4 p [[position]]; float2 t; float4 c; }; struct U { float4 r, c; };"
    "vertex O v(uint i [[vertex_id]], constant U &u [[buffer(0)]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4(u.r.xy + c * u.r.zw, 0, 1); o.t = c; o.c = u.c; return o; }"
    "fragment float4 f(O o [[stage_in]]) { float a = o.c.a * (0.3 + 0.7 * o.t.x); return float4(o.c.rgb * a * (0.5 + 0.5 * o.t.y), a); }"
    "fragment float4 g(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { uint2 p = uint2(o.p.xy); return t.read(uint2(p.x / 2, p.y)) * 0.75 + float4(0.1, 0, 0.05, 0.25); }" options:nil error:&e]; if (!lib) { NSLog(@"%@", e); return 1; }
  id<MTLRenderPipelineState> (^ps)(NSString *, MTLPixelFormat, BOOL) = ^(NSString *n, MTLPixelFormat f, BOOL b) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [lib newFunctionWithName:@"v"]; p.fragmentFunction = [lib newFunctionWithName:n]; p.colorAttachments[0].pixelFormat = f;
    if (b) { p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; } NSError *x = nil; id r = [dev newRenderPipelineStateWithDescriptor:p error:&x]; if (!r) { NSLog(@"%@", x); exit(1); } return r; };
  id<MTLRenderPipelineState> pb = ps(@"f", MTLPixelFormatBGRA8Unorm, YES), pg = ps(@"g", MTLPixelFormatBGRA8Unorm, NO), ph = ps(@"f", MTLPixelFormatBGRA8Unorm_sRGB, YES);
  id<MTLRenderCommandEncoder> (^enc)(id<MTLCommandBuffer>, id<MTLTexture>, BOOL) = ^(id<MTLCommandBuffer> c, id<MTLTexture> t, BOOL limpa) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor]; r.colorAttachments[0].texture = t;
    r.colorAttachments[0].loadAction = limpa ? MTLLoadActionClear : MTLLoadActionLoad; r.colorAttachments[0].clearColor = MTLClearColorMake(.1, .2, .3, .8); r.colorAttachments[0].storeAction = MTLStoreActionStore; return [c renderCommandEncoderWithDescriptor:r]; };
  void (^camadas)(id<MTLRenderCommandEncoder>, int, int) = ^(id<MTLRenderCommandEncoder> en, int n, int s) { for (int i = 0; i < n; i++) { float k = (i * 37 + s * 11) % 17 / 17.f; struct { float r[4], c[4]; } u = { { -1 + k * .5f, -1 + k * .3f, 2 - k, 2 - k * .8f }, { k, 1 - k, .5f, .2f + k * .5f } };
    if (i % 3 == 1) [en setScissorRect:(MTLScissorRect){ (NSUInteger)(40 * i), (NSUInteger)(20 * i), 700, 500 }]; else [en setScissorRect:(MTLScissorRect){ 0, 0, W, H }];
    [en setVertexBytes:&u length:sizeof u atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; } };
  const char *nome[] = { "limpa e camadas", "limpa, depois carrega", "le a si mesma no meio", "le a si mesma desde o inicio", "alvo sRGB", "duas limpezas no mesmo envio", "lida por outra passada", "so limpeza", "textura nova a cada quadro", "textura nova que le a si mesma", "carrega e le a si mesma", "leituras em cadeia com barreira" };
  int ruim = 0;
  for (int cena = 0; cena < 12; cena++) { IOSurfaceRef s = surf(), s2 = surf(); MTLPixelFormat f = cena == 4 ? MTLPixelFormatBGRA8Unorm_sRGB : MTLPixelFormatBGRA8Unorm; id<MTLTexture> t = tex(s, f), t2 = tex(s2, MTLPixelFormatBGRA8Unorm); uint64_t h[8]; double ms = 1e9;
    for (int r = 0; r < 8; r++) @autoreleasepool { if (cena == 8 || cena == 9) t = tex(s, f); id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLRenderCommandEncoder> en = enc(c, t, YES);
      if (cena == 3) [en setFragmentTexture:t atIndex:0];
      if (cena != 7) { [en setRenderPipelineState:cena == 4 ? ph : pb]; camadas(en, 9, cena); }
      if (cena == 2 || cena == 9) { id<MTLTexture> t3 = r & 1 ? [t newTextureViewWithPixelFormat:t.pixelFormat] : t; [en setRenderPipelineState:pg]; [en setFragmentTexture:t3 atIndex:0]; struct { float r[4], c[4]; } u = { { 0, -1, 1, 2 }, { 1, 1, 1, 1 } };
        [en setScissorRect:(MTLScissorRect){ 0, 0, W, H }]; [en setVertexBytes:&u length:sizeof u atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; }
      [en endEncoding];
      if (cena >= 10) { en = enc(c, t, NO); [en setRenderPipelineState:pb]; camadas(en, 3, 4); [en setScissorRect:(MTLScissorRect){ 0, 0, W, H }]; [en setRenderPipelineState:pg]; if (cena == 11) [en textureBarrier]; [en setFragmentTexture:t atIndex:0];
        for (int i = 0; i < (cena == 11 ? 30 : 1); i++) { struct { float r[4], c[4]; } u = { { 0.1f + i * 0.02f, -0.2f, 0.15f, 0.2f }, { 1, 1, 1, 1 } }; if (i) [en textureBarrier]; [en setVertexBytes:&u length:sizeof u atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; }
        [en endEncoding]; }
      if (cena == 1) { en = enc(c, t, NO); [en setRenderPipelineState:pb]; camadas(en, 3, 5); [en endEncoding]; }
      if (cena == 5) { en = enc(c, t, YES); [en setRenderPipelineState:pb]; camadas(en, 5, 7); [en endEncoding]; }
      if (cena == 6) { en = enc(c, t2, YES); [en setRenderPipelineState:pg]; [en setFragmentTexture:t atIndex:0]; struct { float r[4], c[4]; } u = { { -1, -1, 2, 2 }, { 1, 1, 1, 1 } }; [en setVertexBytes:&u length:sizeof u atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [en endEncoding]; }
      [c commit]; [c waitUntilCompleted]; if (c.error) { NSLog(@"%@", c.error); return 1; } ms = MIN(ms, (c.GPUEndTime - c.GPUStartTime) * 1000); h[r] = soma(cena == 6 ? s2 : s); }
    int ig = 1; for (int r = 2; r < 8; r++) if (h[r] != h[r & 1]) ig = 0; if (!ig) ruim++;
    printf("%-30s %016llx %016llx %s\n", nome[cena], h[6], h[7], ig ? "estavel" : "VARIA"); fprintf(stderr, "tempo %-30s %6.2f ms\n", nome[cena], ms); CFRelease(s); CFRelease(s2); }
  return ruim != 0; } }
