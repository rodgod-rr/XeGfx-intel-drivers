// Buffer lido e escrito por indice vindo de dados (fica em descritor), ligado em toda posicao que o Metal aceita: 1, 2 e 4 bytes.
//   [NVMTL_PROCESS_ENV=1 NVMTL_SSBO_ALIGN=n] [PLUGIN=...] posicao-buffer      confere cada valor e os bytes vizinhos contra a CPU
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if (x.lowPower) d = x; if (!d) return 1; NSError *e = nil; id<MTLCommandQueue> q = [d newCommandQueue]; int ruins = 0, tot = 0;
  const char *ts[] = { "uchar", "ushort", "uint", "ushort4", "uint4" }; const int sz[] = { 1, 2, 4, 8, 16 }, al[] = { 1, 2, 4, 8, 16 }, comp[] = { 1, 1, 1, 4, 4 };
  for (int t = 0; t < 5; t++) {
    NSString *s = [NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal; kernel void k(device const %s *a [[buffer(0)]], device %s *o [[buffer(1)]], device const uint *ix [[buffer(2)]], uint i [[thread_position_in_grid]]) { o[ix[i]] = a[ix[i + 64]]; }", ts[t], ts[t]];
    id<MTLLibrary> l = [d newLibraryWithSource:s options:nil error:&e]; id<MTLComputePipelineState> ps = l ? [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"k"] error:&e] : nil; if (!ps) { printf("%s: %s\n", ts[t], e.description.UTF8String); return 1; }
    int r0 = 0, n0 = 0;
    for (int off = 0; off <= 34; off += al[t]) for (int lado = 0; lado < 2; lado++) {
      id<MTLBuffer> a = [d newBufferWithLength:4096 options:0], o = [d newBufferWithLength:4096 options:0], ix = [d newBufferWithLength:1024 options:0]; uint8_t *A = a.contents, *O = o.contents; uint32_t *I = ix.contents; static uint8_t W[4096];
      for (int i = 0; i < 4096; i++) { A[i] = (uint8_t)(i * 7 + (i >> 8) + 1); O[i] = W[i] = 0xee; } for (int i = 0; i < 64; i++) { I[i] = (i * 29 + 3) & 63; I[i + 64] = (i * 13 + 5) & 63; }
      int ao = lado ? 0 : off, oo = lado ? off : 0; for (int i = 0; i < 64; i++) memcpy(W + oo + I[i] * sz[t], A + ao + I[i + 64] * sz[t], sz[t]);
      id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder]; [c setComputePipelineState:ps]; [c setBuffer:a offset:ao atIndex:0]; [c setBuffer:o offset:oo atIndex:1]; [c setBuffer:ix offset:0 atIndex:2]; [c dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(16, 1, 1)]; [c endEncoding]; [cb commit]; [cb waitUntilCompleted];
      int bad = memcmp(O, W, 4096) != 0 || cb.status != MTLCommandBufferStatusCompleted; r0 += bad; n0++; if (bad && r0 <= 3) printf("  %s %s posicao %d errado\n", ts[t], lado ? "escrita" : "leitura", off); }
    printf("%-8s ruins %d de %d\n", ts[t], r0, n0); ruins += r0; tot += n0; }
  printf("total ruins %d de %d\n", ruins, tot); return ruins != 0; } }
