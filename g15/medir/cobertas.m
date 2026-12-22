// Camadas cobertas (nvmtl_cov_*): a janela do Safari refeita (6 camadas inteiras + ladrilhos) e cenas sorteadas; a soma dos pixels
// tem de ser a mesma com NVMTL_COVERED=0 e 1. As funcoes tem os nomes e a interface das do QuartzCore, que e o que o plugin procura.
//   NVMTL_PROCESS_ENV=1 NVMTL_COVERED=0|1 PLUGIN=... cobertas [cenas=600]
#import <Metal/Metal.h>
#include <dlfcn.h>
enum { W = 1339, H = 851 };
typedef struct { float p[4], t[2], t2[2]; float cor[4]; } V;   // 48 bytes, como no WindowServer
static id<MTLDevice> d; static id<MTLCommandQueue> q; static uint32_t sem = 12345; static uint32_t rnd(uint32_t n) { sem = sem * 1664525u + 1013904223u; return (sem >> 8) % n; }
static id<MTLRenderPipelineState> op, mi; static id<MTLTexture> src;
static void ret(V *v, float x, float y, float w, float h, const float c[4]) { for (int i = 0; i < 4; i++) { const int r = i == 1 || i == 2, b = i > 1; v[i] = (V){ { x + r * w, y + b * h, 0, 1 }, { r, b }, { 0, 0 }, { c[0], c[1], c[2], c[3] } }; } }
static unsigned long long soma(id<MTLTexture> t) { id<MTLBuffer> b = [d newBufferWithLength:W * H * 4 options:0]; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
  [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1) toBuffer:b destinationOffset:0 destinationBytesPerRow:W*4 destinationBytesPerImage:0]; [e endEncoding]; [c commit]; [c waitUntilCompleted];
  unsigned long long s = 1469598103934665603ull; const uint32_t *p = b.contents; for (int i = 0; i < W * H; i++) s = (s ^ p[i]) * 1099511628211ull; return s; }
int main(int ac, char **av) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW)) { puts(dlerror()); return 1; } const int cenas = ac > 1 ? atoi(av[1]) : 600;
  for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; q = [d newCommandQueue]; NSError *er = nil;
  id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct I { float4 p [[attribute(0)]]; float2 t [[attribute(1)]]; float4 c [[attribute(3)]]; }; struct O { float4 p [[position]]; float2 t; float4 c; };"
    "vertex O fixed_vert_lph_spc(I i [[stage_in]], constant float4x4 &m [[buffer(2)]]) { O o; o.p = m * i.p; o.t = i.t; o.c = i.c; return o; }"
    "fragment float4 fixed_frag_lph_cph(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { constexpr sampler s(filter::linear); return t.sample(s, o.t) * o.c; }" options:nil error:&er]; if (!l) { puts(er.description.UTF8String); return 1; }
  MTLVertexDescriptor *vd = [MTLVertexDescriptor new]; vd.attributes[0].format = MTLVertexFormatFloat4; vd.attributes[1].format = MTLVertexFormatFloat2; vd.attributes[1].offset = 16; vd.attributes[3].format = MTLVertexFormatFloat4; vd.attributes[3].offset = 32;
  for (int i = 0; i < 4; i++) if (i != 2) vd.attributes[i].bufferIndex = 1; vd.layouts[1].stride = 48;
  for (int b = 0; b < 2; b++) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"fixed_vert_lph_spc"]; p.fragmentFunction = [l newFunctionWithName:@"fixed_frag_lph_cph"]; p.vertexDescriptor = vd; p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    if (b) { p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; }
    id x = [d newRenderPipelineStateWithDescriptor:p error:&er]; if (!x) { puts(er.description.UTF8String); return 1; } if (b) mi = x; else op = x; }
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; id<MTLTexture> alvo = [d newTextureWithDescriptor:td];
  td.width = td.height = 256; td.usage = MTLTextureUsageShaderRead; src = [d newTextureWithDescriptor:td]; { uint32_t *p = malloc(256 * 1024); for (int i = 0; i < 65536; i++) p[i] = (uint32_t)(i * 2654435761u); [src replaceRegion:MTLRegionMake2D(0,0,256,256) mipmapLevel:0 withBytes:p bytesPerRow:1024]; free(p); }
  id<MTLBuffer> ib = [d newBufferWithLength:12 options:0]; memcpy(ib.contents, (uint16_t[]){ 0, 1, 2, 0, 2, 3 }, 12);
  const float m[16] = { 2.0f / W, 0, 0, 0, 0, -2.0f / H, 0, 0, 0, 0, 0, 0, -1, 1, 0, 1 }; id<MTLBuffer> mb = [d newBufferWithBytes:m length:64 options:0];
  // 1: a janela do Safari: m O m O O O(todas inteiras) + 1322 de largura + 6 ladrilhos
  { double t[40]; float c[4] = { .5, .6, .7, .8 }; for (int r = 0; r < 40; r++) @autoreleasepool { id<MTLBuffer> vb = [d newBufferWithLength:48 * 4 * 13 options:0]; V *v = vb.contents; for (int i = 0; i < 6; i++) ret(v + 4 * i, 0, 0, W, H, c); ret(v + 24, 0, 0, 1322, 761, c);
      const float lx[] = { 0, 512, 1024, 1322 }; for (int i = 0; i < 6; i++) ret(v + 28 + 4 * i, lx[i % 3], i < 3 ? 249 : 0, lx[i % 3 + 1] - lx[i % 3], i < 3 ? 512 : 249, c);
      id<MTLCommandBuffer> cb = [q commandBuffer]; for (int k = 0; k < 3; k++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new]; rp.colorAttachments[0].texture = alvo; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp]; [e setVertexBuffer:mb offset:0 atIndex:2]; [e setFragmentTexture:src atIndex:0];
        for (int i = 0; i < 13; i++) { [e setRenderPipelineState:i == 0 || i == 2 ? mi : op]; [e setVertexBuffer:vb offset:192 * i atIndex:1]; [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0]; } [e endEncoding]; }
      [cb commit]; [cb waitUntilCompleted]; t[r] = (cb.GPUEndTime - cb.GPUStartTime) * 1e3 / 3; if (cb.error) puts(cb.error.description.UTF8String); }
    qsort_b(t, 40, sizeof *t, ^(const void *a, const void *b) { return *(double *)a < *(double *)b ? -1 : 1; }); printf("tempo janela do Safari: %.2f ms (mediana %.2f)\n", t[0], t[20]); printf("janela soma %016llx\n", soma(alvo)); }
  // 2: cenas sorteadas
  for (int s = 0; s < cenas; s++) @autoreleasepool { const int n = 2 + rnd(12); id<MTLBuffer> vb = [d newBufferWithLength:192 * n options:0]; V *v = vb.contents; const BOOL tarde = rnd(3) == 0, meio = rnd(4) == 0; V *fim = calloc(n, 192);
    for (int i = 0; i < n; i++) { float c[4] = { rnd(256) / 255.0f, rnd(256) / 255.0f, rnd(256) / 255.0f, rnd(4) ? 1 : .4f }; float x = 0, y = 0, w = W, h = H; const int k = rnd(6);
      if (k == 1) { x = rnd(40); y = rnd(40); w = W - x - rnd(40); h = H - y - rnd(40); } else if (k == 2) { x = rnd(W); y = rnd(H); w = rnd(W); h = rnd(H); } else if (k == 3) { x = rnd(100) / 50.0f; y = rnd(100) / 50.0f; w = W - rnd(200) / 50.0f; h = H - rnd(200) / 50.0f; } else if (k == 4) { x = -(float)rnd(50); y = -(float)rnd(50); w = W + 60; h = H + 60; }
      ret(fim + 4 * i, x, y, w, h, c); if (rnd(12) == 0) fim[4 * i + 2].p[0] -= 90;   // as vezes nao e retangulo
      if (tarde) ret(v + 4 * i, 0, 0, W, H, c); else memcpy(v + 4 * i, fim + 4 * i, 192); }
    id<MTLCommandBuffer> cb = [q commandBuffer]; MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new]; rp.colorAttachments[0].texture = alvo; rp.colorAttachments[0].loadAction = rnd(2) ? MTLLoadActionClear : MTLLoadActionLoad; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp]; [e setVertexBuffer:mb offset:0 atIndex:2]; [e setFragmentTexture:src atIndex:0]; if (rnd(5) == 0) [e setViewport:(MTLViewport){ rnd(30), rnd(30), W - rnd(60), H - rnd(60), 0, 1 }];
    for (int i = 0; i < n; i++) { if (meio && i == n / 2) { [e endEncoding]; rp.colorAttachments[0].loadAction = MTLLoadActionLoad; e = [cb renderCommandEncoderWithDescriptor:rp]; [e setVertexBuffer:mb offset:0 atIndex:2]; [e setFragmentTexture:src atIndex:0]; }
      if (rnd(4) == 0) { const uint32_t x = rnd(200), y = rnd(200); [e setScissorRect:(MTLScissorRect){ x, y, W - x - rnd(200), H - y - rnd(200) }]; } else if (rnd(3) == 0) [e setScissorRect:(MTLScissorRect){ 0, 0, W, H }];
      [e setRenderPipelineState:rnd(3) ? op : mi]; [e setVertexBuffer:vb offset:192 * i atIndex:1]; [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0]; }
    [e endEncoding]; memcpy(v, fim, 192 * n); free(fim); [cb commit]; [cb waitUntilCompleted]; if (cb.error) puts(cb.error.description.UTF8String); printf("cena %d %016llx\n", s, soma(alvo)); }
} return 0; }
