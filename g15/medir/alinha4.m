// Shader de desenho que le half4/float4/ushort3 (alinhamento prometido de 8 e 16 bytes) de um buffer ligado num deslocamento qualquer.
// Confere cada valor contra a CPU. NVMTL_PROCESS_ENV=1 [NVMTL_SAFE_ALIGN4=1] [PLUGIN=...] out/alinha4
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> dev = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; id<MTLCommandQueue> q = [dev newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct S { half4 h[8]; float4 f[4]; ushort3 u[8]; };"
    "vertex float4 v(uint i [[vertex_id]]) { return float4(float2(i & 1, i >> 1) * 4 - 1, 0, 1); }"
    "fragment float4 f(float4 p [[position]], constant S &s [[buffer(0)]]) { uint x = uint(p.x), y = uint(p.y);"
    " if (y == 0) return float4(s.h[x & 7]); if (y == 1) return s.f[x & 3]; if (y == 2) return float4(float3(s.u[x & 7]), 1);"
    " return float4(s.h[0].x + s.h[1].y, s.h[2].z + s.h[7].w, s.f[1].y + s.f[3].z, float(s.u[5].z)); }" options:nil error:&e]; if (!lib) { NSLog(@"%@", e); return 1; }
  MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [lib newFunctionWithName:@"v"]; pd.fragmentFunction = [lib newFunctionWithName:@"f"]; pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
  id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:pd error:&e]; if (!ps) { NSLog(@"%@", e); return 1; }
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:8 height:4 mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget; d.storageMode = MTLStorageModePrivate; id<MTLTexture> t = [dev newTextureWithDescriptor:d];
  id<MTLBuffer> b = [dev newBufferWithLength:4096 options:MTLResourceStorageModeShared], o = [dev newBufferWithLength:8 * 4 * 16 options:MTLResourceStorageModeShared];
  int off[] = { 0, 4, 8, 12, 16, 20, 28, 36, 60, 4096 - 212, 2, 6 }; int ruim = 0;
  for (int k = 0; k < 12; k++) { char *base = (char *)b.contents + off[k]; memset(b.contents, 0xab, 4096); __fp16 h[8][4]; float f[4][4]; uint16_t u[8][4];
    for (int i = 0; i < 8; i++) for (int j = 0; j < 4; j++) { h[i][j] = i * 4 + j + 0.5f + k; u[i][j] = 1000 + i * 10 + j + k; } for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) f[i][j] = 100 + i * 4 + j + k;
    memcpy(base, h, 64); memcpy(base + 64, f, 64); memcpy(base + 128, u, 64);
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = t; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLRenderCommandEncoder> en = [c renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:ps]; [en setFragmentBuffer:b offset:off[k] atIndex:0]; [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [en endEncoding];
    id<MTLBlitCommandEncoder> bl = [c blitCommandEncoder]; [bl copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(8, 4, 1) toBuffer:o destinationOffset:0 destinationBytesPerRow:128 destinationBytesPerImage:512]; [bl endEncoding]; [c commit]; [c waitUntilCompleted];
    const float (*r)[8][4] = o.contents; int er = 0; for (int x = 0; x < 8; x++) for (int j = 0; j < 4; j++) { er += r[0][x][j] != (float)h[x][j]; er += r[1][x][j] != f[x & 3][j]; er += r[2][x][j] != (j < 3 ? u[x][j] : 1); }
    er += r[3][0][0] != (float)(h[0][0] + h[1][1]) || r[3][0][1] != (float)(h[2][2] + h[7][3]) || r[3][0][2] != f[1][1] + f[3][2] || r[3][0][3] != u[5][2];
    printf("deslocamento %4d: %d erros%s%s\n", off[k], er, off[k] % 4 ? " (fora da regra do Metal, so informativo)" : "", c.error ? " ERRO DE GPU" : ""); if (!(off[k] % 4)) ruim += er; }
  printf(ruim ? "FALHOU\n" : "OK\n"); return ruim != 0; } }
