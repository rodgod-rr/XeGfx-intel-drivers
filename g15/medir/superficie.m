// Custo de GPU de desenhar uma janela inteira (1339x851) a partir de uma IOSurface (como as janelas dos apps) ou de uma
// textura comum, num alvo comum ou IOSurface, em tamanho natural, um pouco reduzida, com e sem mistura.
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/superficie.m -o superficie && ./superficie
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#import <objc/runtime.h>
#include <dlfcn.h>
enum { W = 1339, H = 851, N = 10, R = 12 };
static id<MTLDevice> dev; static id<MTLCommandQueue> q;
static id<MTLTexture> tex(int ios, MTLTextureUsage u) {
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = u;
  if (!ios) { d.storageMode = MTLStorageModePrivate; return [dev newTextureWithDescriptor:d]; }
  size_t bpr = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, W * 4);
  IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(bpr), (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')});
  IOSurfaceLock(s, 0, NULL); uint32_t *p = IOSurfaceGetBaseAddress(s); for (size_t i = 0; i < bpr * H / 4; i++) { const size_t x = i % (bpr / 4), y = i / (bpr / 4); const uint32_t r = (uint32_t)(i * 2654435761u >> 8);
    // LISO=1: como uma janela (fundo liso, barra lateral, linhas de texto), que a compressao de cor alcanca; sem isso, ruido
    p[i] = !getenv("LISO") ? 0xff000000u | r : y % 24 < 10 && x > 300 && x < 1100 && (r & 0x300) == 0 ? 0xff202020u : x < 260 ? 0xffe8e8ecu : 0xfffcfcfcu; } IOSurfaceUnlock(s, 0, NULL);
  return [dev newTextureWithDescriptor:d iosurface:s plane:0]; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(void) { @autoreleasepool {
  // PLUGIN=<binario>: usa um plugin compilado a parte, so neste processo (a classe carregada primeiro vale)
  if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; 
  if (getenv("LSH")) setenv("NVMTL_LINEAR_SHADOW", getenv("LSH"), 1);   // so agora: cada plugin apaga NVMTL_* ao abrir, e o instalado abre junto
  if (getenv("PLUGIN")) printf("plugin: %s\n", class_getImageName(object_getClass(dev))); q = [dev newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct O { float4 p [[position]]; float2 t; };"
    "vertex O v(uint i [[vertex_id]], constant float &k [[buffer(0)]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4((c * 2 - 1) * k, 0, 1); o.t = float2(c.x, 1 - c.y); return o; }"
    "fragment float4 f(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear); return t.sample(s, o.t); }" options:nil error:&e]; if (!lib) { NSLog(@"%@", e); return 1; }
  id<MTLRenderPipelineState> ps[2]; for (int b = 0; b < 2; b++) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [lib newFunctionWithName:@"v"]; p.fragmentFunction = [lib newFunctionWithName:@"f"]; p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    if (b) { p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; }
    ps[b] = [dev newRenderPipelineStateWithDescriptor:p error:&e]; if (!ps[b]) { NSLog(@"%@", e); return 1; } }
  id<MTLTexture> src[2], dst[2]; for (int i = 0; i < 2; i++) { src[i] = tex(i, MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget); dst[i] = tex(i, MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget); }
  { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:src[1] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1) toTexture:src[0] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)]; [b endEncoding]; [c commit]; [c waitUntilCompleted]; }
  // PERFIL=1: pede ao plugin o tempo, os desenhos e os pixels de cada passada deste processo (log nvmtl-passtime-<pid>.log)
  if (getenv("PERFIL")) { FILE *f = fopen("/tmp/nvmtl-passtime-request", "w"); if (f) { fprintf(f, "5000 pixels pid %d", getpid()); fclose(f); } printf("pid %d\n", getpid()); }
  printf("ms de GPU por passada de %dx%d (menor e mediana de %d envios de %d passadas)\n", W, H, R, N);
  for (int s = 0; s < 2; s++) for (int d = 0; d < 2; d++) for (int z = 0; z < 2; z++) for (int b = 0; b < 2; b++) { double t[R]; float k = z ? 0.93f : 1.0f;
    for (int r = 0; r < R; r++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer];
      for (int i = 0; i < N; i++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = dst[d]; rp.colorAttachments[0].loadAction = b ? MTLLoadActionLoad : MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:ps[b]]; [en setVertexBytes:&k length:4 atIndex:0]; [en setFragmentTexture:src[s] atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [en endEncoding]; }
      [c commit]; [c waitUntilCompleted]; t[r] = (c.GPUEndTime - c.GPUStartTime) * 1000 / N; if (c.error) { NSLog(@"%@", c.error); return 1; } }
    qsort(t, R, sizeof *t, cmp); printf("de %-9s para %-9s %-8s %-11s %6.2f %6.2f\n", s ? "IOSurface" : "comum", d ? "IOSurface" : "comum", z ? "reduzida" : "natural", b ? "com mistura" : "sem mistura", t[0], t[R / 2]); }
  // como a janela do Safari na saida da tela cheia: limpa + V desenhos com mistura na mesma passada; direto no alvo linear, ou num alvo comum copiado no fim
  int vs[] = { 1, 2, 4, 8 }; id<MTLRenderPipelineState> cop = ps[0];
  for (int vi = 0; vi < 4; vi++) for (int modo = 0; modo < 2; modo++) { double t[R]; float k = 1;
    for (int r = 0; r < R; r++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer];
      for (int i = 0; i < 4; i++) for (int e2 = 0; e2 <= modo; e2++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = e2 || !modo ? dst[1] : dst[0]; rp.colorAttachments[0].loadAction = e2 ? MTLLoadActionDontCare : MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:e2 ? cop : ps[1]]; [en setVertexBytes:&k length:4 atIndex:0]; [en setFragmentTexture:e2 ? dst[0] : src[1] atIndex:0];
        for (int n = 0; n < (e2 ? 1 : vs[vi]); n++) [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [en endEncoding]; }
      [c commit]; [c waitUntilCompleted]; t[r] = (c.GPUEndTime - c.GPUStartTime) * 1000 / 4; if (c.error) { NSLog(@"%@", c.error); return 1; } }
    qsort(t, R, sizeof *t, cmp); printf("limpa + %d com mistura, %-28s %6.2f %6.2f\n", vs[vi], modo ? "alvo comum + copia no linear" : "direto no linear", t[0], t[R / 2]); } } }
