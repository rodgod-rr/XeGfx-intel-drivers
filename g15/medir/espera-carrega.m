// Procura a espera fixa (~180 us) que o WindowServer tem antes de passadas pequenas que carregam uma imagem comum. Cada caso faz 24
// passadas pequenas no mesmo envio; o tempo vem do passtime do plugin (gap_us). Rodar: NVMTL_PROCESS_ENV=1 [PLUGIN=...] out/espera-carrega
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { setvbuf(stdout, NULL, _IOLBF, 0); if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> dev = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; id<MTLCommandQueue> q = [dev newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct O { float4 p [[position]]; float2 t; };"
    "vertex O v(uint i [[vertex_id]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4(c * 2 - 1, 0, 1); o.t = c; return o; }"
    "fragment float4 f(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear); return t.sample(s, o.t) * 0.9 + 0.01; }" options:nil error:&e]; if (!lib) { NSLog(@"%@", e); return 1; }
  MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [lib newFunctionWithName:@"v"]; pd.fragmentFunction = [lib newFunctionWithName:@"f"]; pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
  id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:pd error:&e]; if (!ps) return 1;
  id<MTLTexture> (^tx)(int) = ^(int n) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:n height:n mipmapped:NO]; d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; d.storageMode = MTLStorageModePrivate; return [dev newTextureWithDescriptor:d]; };
  FILE *f = fopen("/tmp/nvmtl-passtime-request", "w"); if (f) { fprintf(f, "20000 pid %d", getpid()); fclose(f); } printf("pid %d\n", getpid());
  const char *nome[] = { "fixas, carrega", "fixas, limpa", "novas, carrega", "novas, limpa", "novas, DontCare", "novas 400px, carrega", "pedaco 48 de 1440x1440, limpa", "pedaco 48 de 512, limpa", "1440 inteira, limpa, desenho so em 48", "1440 inteira, carrega, desenho so em 48", "pedaco 48 de 1440, limpa, so 2 texturas" };
  for (int k = 0; k < 11; k++) { int n = k == 5 ? 400 : k == 6 || k >= 8 ? 1440 : k == 7 ? 512 : 48; NSMutableArray *fix = [NSMutableArray new]; for (int i = 0; i < 25; i++) [fix addObject:tx(n)];
    for (int r = 0; r < 5; r++) @autoreleasepool { NSMutableArray *a = k < 2 || k >= 6 ? fix : [NSMutableArray new]; if (k >= 2 && k < 6) for (int i = 0; i < 25; i++) [a addObject:tx(n)]; id<MTLCommandBuffer> c = [q commandBuffer];
      for (int i = 0; i < 24; i++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = a[k == 10 ? (i + 1) & 1 : i + 1]; rp.colorAttachments[0].loadAction = k == 1 || k == 3 || (k >= 6 && k != 9) ? MTLLoadActionClear : k == 4 ? MTLLoadActionDontCare : MTLLoadActionLoad; rp.colorAttachments[0].storeAction = MTLStoreActionStore; if (k == 6 || k == 7 || k == 10) rp.renderTargetWidth = rp.renderTargetHeight = 48;
        id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:ps]; [en setFragmentTexture:a[k == 10 ? i & 1 : i] atIndex:0]; if (k == 8 || k == 9) [en setScissorRect:(MTLScissorRect){ 0, 0, 48, 48 }]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [en endEncoding]; }
      [c commit]; [c waitUntilCompleted]; if (c.error) { NSLog(@"%@", c.error); return 1; } } printf("caso %d %s\n", k, nome[k]); } } }
