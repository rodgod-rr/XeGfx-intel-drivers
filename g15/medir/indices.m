// fixIndexBuffer do OpenGL da Apple (refaz a lista de indices de cada desenho) na GPU Intel, sozinho e seguido de desenho.
//   indices     para cada posicao de origem (0 a 34 bytes) e cada tamanho, confere a lista escrita: 0x24a = copia de uint16, 0x25c = quadrados sem lista
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if (x.lowPower) d = x; if (!d) return 1; NSError *e = nil;
  id<MTLLibrary> l = [d newLibraryWithURL:[NSURL fileURLWithPath:@"/System/Library/Extensions/AppleMetalOpenGLRenderer.bundle/Contents/Resources/default.metallib"] error:&e];
  id<MTLCommandQueue> q = [d newCommandQueue]; uint32_t keys[2] = { 0x24a, 0x25c };
  for (int k = 0; k < 2; k++) { MTLFunctionConstantValues *fc = [MTLFunctionConstantValues new]; [fc setConstantValue:&keys[k] type:MTLDataTypeUInt atIndex:1];
    id<MTLFunction> f = [l newFunctionWithName:@"fixIndexBuffer" constantValues:fc error:&e]; id<MTLComputePipelineState> ps = f ? [d newComputePipelineStateWithFunction:f error:&e] : nil; if (!ps) { printf("%s\n", e.description.UTF8String); return 1; }
    int ruins = 0, tot = 0; uint32_t ns[] = { 6, 18, 24, 54, 60, 108, 330 };
    for (int ni = 0; ni < 7; ni++) { uint32_t n = k ? 4 * (ni + 1) : ns[ni]; printf("chave %x n %u:", keys[k], n);
      for (int off = 0; off <= 34; off += 2) { id<MTLBuffer> a = [d newBufferWithLength:8192 options:0], o = [d newBufferWithLength:4096 options:0]; memset(o.contents, 0xee, 4096);
        uint16_t *s = (uint16_t *)((char *)a.contents + off); for (int i = 0; i < 1024; i++) s[i] = 1000 + i;
        id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLComputeCommandEncoder> ce = [cb computeCommandEncoder]; [ce setBuffer:k ? nil : a offset:k ? 0 : off atIndex:0]; [ce setBuffer:o offset:0 atIndex:1]; [ce setBytes:&n length:4 atIndex:2]; [ce setComputePipelineState:ps];
        NSUInteger t = k ? n / 2 : n / 3; [ce dispatchThreads:MTLSizeMake(t, 1, 1) threadsPerThreadgroup:MTLSizeMake(MIN(t, 64ul), 1, 1)]; [ce endEncoding]; [cb commit]; [cb waitUntilCompleted];
        uint16_t *r = o.contents; int err = 0; if (!k) { for (uint32_t i = 0; i < n; i++) err += r[i] != s[i - i % 3 + (i % 3 + 2) % 3]; }
        tot++; ruins += err > 0; if (off == 0 || err) { uint32_t *w = o.contents; if (k) printf(" u32 %u %u %u %u %u %u", w[0], w[1], w[2], w[3], w[4], w[5]); else printf(" [%d: %d errados, %u %u %u %u %u %u]", off, err, r[0], r[1], r[2], r[3], r[4], r[5]); } if (k) break; }
      puts(""); }
    printf("ruins %d de %d\n", ruins, tot); } } }
