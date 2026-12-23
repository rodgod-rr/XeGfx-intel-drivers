// Quanto renderia pintar a tela numa imagem comum e copiar no fim. Um envio com P passadas que CARREGAM um alvo 1920x1080 e misturam uma textura
// numa area A: 0 direto na IOSurface (linear); 1 copia tudo para a imagem comum, pinta, copia tudo de volta; 2 idem, so a area; 3 so a volta da area.
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/tela-comum.m -o out/tela-comum
//   NVMTL_PROCESS_ENV=1 PLUGIN=... out/tela-comum          (ms de GPU por envio, menor e mediana de 60; a soma tem de ser igual nas quatro)
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
enum { W = 1920, H = 1080 };
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; id<MTLCommandQueue> q = [d newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct V { float4 p [[position]]; float2 t; };"
    "vertex V v(uint i [[vertex_id]]) { float2 k = float2(i & 1, i >> 1); return { float4(k * 2 - 1, 0, 1), k }; }"
    "fragment half4 f(V v [[stage_in]], texture2d<half> t [[texture(0)]], constant half4 &c [[buffer(0)]]) { constexpr sampler s(filter::linear); return t.sample(s, v.t) * c; }" options:nil error:&e];
  MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [l newFunctionWithName:@"v"]; pd.fragmentFunction = [l newFunctionWithName:@"f"]; MTLRenderPipelineColorAttachmentDescriptor *ca = pd.colorAttachments[0];
  ca.pixelFormat = 80; ca.blendingEnabled = YES; ca.sourceRGBBlendFactor = MTLBlendFactorOne; ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha; ca.sourceAlphaBlendFactor = MTLBlendFactorOne; ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
  id<MTLRenderPipelineState> ps = [d newRenderPipelineStateWithDescriptor:pd error:&e]; if (!ps) { NSLog(@"%@", e); return 1; }
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:W height:H mipmapped:NO]; td.usage = 5; td.storageMode = MTLStorageModePrivate; id<MTLTexture> comum = [d newTextureWithDescriptor:td], fonte = [d newTextureWithDescriptor:td];
  IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(W * 4), (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')});
  td.storageMode = MTLStorageModeShared; id<MTLTexture> tela = [d newTextureWithDescriptor:td iosurface:s plane:0]; id<MTLBuffer> b = [d newBufferWithLength:W * H * 4 options:0]; uint32_t *w = b.contents;
  for (int i = 0; i < W * H; i++) { uint32_t a = 64 + (i * 2654435761u >> 25); w[i] = a << 24 | (a * (i % W) / W) << 16 | (a * (i / W) / H) << 8 | a / 2; }
  void (^cp)(id<MTLCommandBuffer>, id, id, MTLRegion) = ^(id<MTLCommandBuffer> c, id x, id y, MTLRegion r) { id<MTLBlitCommandEncoder> k = [c blitCommandEncoder]; [k copyFromTexture:x sourceSlice:0 sourceLevel:0 sourceOrigin:r.origin sourceSize:r.size toTexture:y destinationSlice:0 destinationLevel:0 destinationOrigin:r.origin]; [k endEncoding]; };
  { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> k = [c blitCommandEncoder]; [k copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:W * 4 sourceBytesPerImage:W * H * 4 sourceSize:MTLSizeMake(W, H, 1) toTexture:fonte destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)]; [k endEncoding]; [c commit]; [c waitUntilCompleted]; }
  const struct { const char *n; int p; MTLRegion r; } T[] = { { "entrar: 5 passadas de 0,46 da tela", 5, MTLRegionMake2D(0, 0, 1920, 497) }, { "sair: 6 de 0,28", 6, MTLRegionMake2D(200, 200, 1200, 484) }, { "1 passada da tela toda", 1, MTLRegionMake2D(0, 0, W, H) }, { "parado: 1 de 480x240", 1, MTLRegionMake2D(300, 300, 480, 240) } };
  for (int t = 0; t < 4; t++) for (int m = 0; m < 4; m++) { double g[60]; memset(IOSurfaceGetBaseAddress(s), 0x40, W * H * 4); MTLRegion R = T[t].r, F = MTLRegionMake2D(0, 0, W, H);
    { id<MTLCommandBuffer> c = [q commandBuffer]; cp(c, tela, comum, F); [c commit]; [c waitUntilCompleted]; }
    for (int n = 0; n < 60; n++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLTexture> alvo = m ? comum : tela; if (m == 1 || m == 2) cp(c, tela, comum, m == 1 ? F : R);
      for (int p = 0; p < T[t].p; p++) { MTLRenderPassDescriptor *rd = [MTLRenderPassDescriptor new]; rd.colorAttachments[0].texture = alvo; rd.colorAttachments[0].loadAction = MTLLoadActionLoad; rd.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> k = [c renderCommandEncoderWithDescriptor:rd]; [k setRenderPipelineState:ps]; [k setScissorRect:(MTLScissorRect){ R.origin.x, R.origin.y, R.size.width, R.size.height }]; __fp16 cor[4] = { .5, .5, .5, .5 }; [k setFragmentBytes:cor length:8 atIndex:0]; [k setFragmentTexture:fonte atIndex:0]; [k drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [k endEncoding]; }
      if (m) cp(c, comum, tela, m == 1 ? F : R); [c commit]; [c waitUntilCompleted]; g[n] = (c.GPUEndTime - c.GPUStartTime) * 1e3; }
    IOSurfaceLock(s, 1, NULL); uint64_t x = 14695981039346656037ull; const uint32_t *p = IOSurfaceGetBaseAddress(s); for (int i = 0; i < W * H; i++) x = (x ^ p[i]) * 1099511628211ull; IOSurfaceUnlock(s, 1, NULL);
    qsort(g, 60, 8, cmp); printf("%-36s %-22s menor %5.2f  mediana %5.2f ms  soma %016llx\n", T[t].n, (const char *[]){ "direto na tela", "comum, copia tudo", "comum, copia a area", "comum fica, volta area" }[m], g[0], g[30], x); } } return 0; }
