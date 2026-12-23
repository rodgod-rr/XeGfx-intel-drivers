// Quanto custa um pixel de composicao, por tipo de alvo e de textura lida (superficie de janela = IOSurface linear; comum = imagem privada), com e sem mistura;
// e a banda crua (copia de buffer). ns por pixel de GPU, menor de 25 envios de 8 passadas 1920x1080. A soma do alvo tem de ser igual entre fontes.
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/leitura.m -o out/leitura
//   NVMTL_PROCESS_ENV=1 NVMTL_NO_FBFETCH=1 PLUGIN=... out/leitura
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
enum { W = 1920, H = 1080, P = 8, N = 25 };
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; id<MTLCommandQueue> q = [d newCommandQueue]; NSError *e = nil;
  id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct V { float4 p [[position]]; float2 t; };"
    "vertex V v(uint i [[vertex_id]]) { float2 k = float2(i & 1, i >> 1); return { float4(k.x * 2 - 1, 1 - k.y * 2, 0, 1), k }; }"
    "fragment half4 f(V v [[stage_in]], texture2d<half> t [[texture(0)]]) { constexpr sampler s(filter::nearest); return t.sample(s, v.t) * .5h; }"
    "fragment half4 g(V v [[stage_in]], texture2d<half> t [[texture(0)]]) { constexpr sampler s(filter::linear); return t.sample(s, v.t) * .5h; }"
    "fragment half4 c(V v [[stage_in]]) { return half4(.1h, .2h, .3h, .5h); }"
    "kernel void k(device const float4 *a [[buffer(0)]], device float4 *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { b[i] = a[i]; }" options:nil error:&e]; if (!l) { NSLog(@"%@", e); return 1; }
  id<MTLRenderPipelineState> (^mk)(NSString *, BOOL) = ^(NSString *f, BOOL m) { MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [l newFunctionWithName:@"v"]; pd.fragmentFunction = [l newFunctionWithName:f];
    MTLRenderPipelineColorAttachmentDescriptor *a = pd.colorAttachments[0]; a.pixelFormat = 80; a.blendingEnabled = m; a.destinationRGBBlendFactor = a.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; return [d newRenderPipelineStateWithDescriptor:pd error:nil]; };
  id<MTLTexture> t[4]; IOSurfaceRef s[2]; MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:W height:H mipmapped:NO]; td.usage = 5; size_t bpr = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, W * 4);
  for (int i = 0; i < 2; i++) { s[i] = IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(bpr), (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')});
    td.storageMode = MTLStorageModePrivate; t[i] = [d newTextureWithDescriptor:td]; td.storageMode = MTLStorageModeManaged; t[i + 2] = [d newTextureWithDescriptor:td iosurface:s[i] plane:0]; }   // 0 alvo comum, 1 fonte comum, 2 alvo janela, 3 fonte janela
  IOSurfaceLock(s[1], 0, NULL); uint32_t *w = IOSurfaceGetBaseAddress(s[1]); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) w[y * (int)(bpr / 4) + x] = (uint32_t)(y * W + x) * 2654435761u | 0x40000000u; IOSurfaceUnlock(s[1], 0, NULL);
  void (^cp)(id, id) = ^(id a, id b) { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> k = [c blitCommandEncoder]; [k copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, H, 1) toTexture:b destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)]; [k endEncoding]; [c commit]; [c waitUntilCompleted]; };
  cp(t[3], t[1]);
  // alvo linear na memoria do proprio driver (textura sobre um buffer privado): linear como a janela, mas com a politica de cache das imagens comuns
  id<MTLBuffer> lb = [d newBufferWithLength:bpr * H options:MTLResourceStorageModePrivate]; td.storageMode = MTLStorageModePrivate; id<MTLTexture> lin = [lb newTextureWithDescriptor:td offset:0 bytesPerRow:bpr]; if (!lin) puts("sem textura linear");
  NSString *fs[3] = { @"c", @"f", @"g" }; const char *fn[3] = { "cor lisa", "textura 1:1", "textura filtrada" };
  for (int al = 0; al < (lin ? 3 : 2); al++) for (int m = 0; m < 2; m++) for (int f = 0; f < 3; f++) for (int fo = 0; fo < (f ? 2 : 1); fo++) { id<MTLRenderPipelineState> ps = mk(fs[f], m); double menor = 1e9; id<MTLTexture> alvo = al == 2 ? lin : t[al * 2];
    for (int n = 0; n < N; n++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer]; for (int p = 0; p < P; p++) { MTLRenderPassDescriptor *rd = [MTLRenderPassDescriptor new]; rd.colorAttachments[0].texture = alvo; rd.colorAttachments[0].loadAction = p ? MTLLoadActionLoad : MTLLoadActionClear; rd.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> k = [c renderCommandEncoderWithDescriptor:rd]; [k setRenderPipelineState:ps]; if (f) [k setFragmentTexture:t[1 + fo * 2] atIndex:0]; [k drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [k endEncoding]; }
      [c commit]; [c waitUntilCompleted]; menor = MIN(menor, (c.GPUEndTime - c.GPUStartTime) * 1e9 / P / W / H); }
    if (al != 1) cp(alvo, t[2]); IOSurfaceLock(s[0], 1, NULL); uint64_t h = 14695981039346656037ull; const uint32_t *r = IOSurfaceGetBaseAddress(s[0]); for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) h = (h ^ r[y * (int)(bpr / 4) + x]) * 1099511628211ull; IOSurfaceUnlock(s[0], 1, NULL);
    printf("alvo %-6s %-12s %-16s %-6s  %5.2f ns/px  %016llx\n", al == 2 ? "linear" : al ? "janela" : "comum", m ? "com mistura" : "sem mistura", fn[f], f ? fo ? "janela" : "comum" : "-", menor, h); }
  id<MTLComputePipelineState> kp = [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"k"] error:nil]; const NSUInteger Z = 256u << 20;
  for (int modo = 0; modo < 2; modo++) { id<MTLBuffer> a = [d newBufferWithLength:Z options:modo ? MTLResourceStorageModeShared : MTLResourceStorageModePrivate], b = [d newBufferWithLength:Z options:modo ? MTLResourceStorageModeShared : MTLResourceStorageModePrivate]; double mk_ = 1e9, mb = 1e9;
    for (int n = 0; n < 8; n++) @autoreleasepool { id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLComputeCommandEncoder> k = [c computeCommandEncoder]; [k setComputePipelineState:kp]; [k setBuffer:a offset:0 atIndex:0]; [k setBuffer:b offset:0 atIndex:1]; [k dispatchThreads:MTLSizeMake(Z / 16, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)]; [k endEncoding]; [c commit]; [c waitUntilCompleted]; if (n) mk_ = MIN(mk_, c.GPUEndTime - c.GPUStartTime);
      c = [q commandBuffer]; id<MTLBlitCommandEncoder> z = [c blitCommandEncoder]; [z copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:Z]; [z endEncoding]; [c commit]; [c waitUntilCompleted]; if (n) mb = MIN(mb, c.GPUEndTime - c.GPUStartTime); }
    printf("copia de 256 MB, %s: calculo %.1f GB/s, copia do Metal %.1f GB/s (le e grava: o dobro na memoria)\n", modo ? "compartilhada" : "privada", Z / mk_ / 1e9, Z / mb / 1e9); }
  } return 0; }
