// A tela numa imagem comum (NVMTL_SCREEN_TILED) tem de dar a MESMA imagem, tambem quando algo a le ou grava no meio do envio. Cada cena
// desenha numa IOSurface 1920x1080 por 10 quadros, cada um por cima do anterior; saida = soma dos bytes, erro = tempo por envio, no relogio (com a copia de entrada) e de GPU.
//   NVMTL_PROCESS_ENV=1 NVMTL_NO_FBFETCH=1 NVMTL_SCREEN_TILED=0|2 PLUGIN=<binario dentro de um pacote completo> out/tela-meio [cena]
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework IOSurface g15/medir/tela-meio.m -o out/tela-meio
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
enum { W = 1920, H = 1080 };
static id<MTLDevice> dev; static id<MTLRenderPipelineState> pb, pg, ps, pv, pab; static id<MTLComputePipelineState> pc;
static IOSurfaceRef surf(void) { size_t bpr = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, W * 4);
  return IOSurfaceCreate((__bridge CFDictionaryRef)@{(id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(bpr), (id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')}); }
static id<MTLTexture> tex(IOSurfaceRef s, int w, int h) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
  d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView; d.storageMode = s ? MTLStorageModeManaged : MTLStorageModePrivate;
  return s ? [dev newTextureWithDescriptor:d iosurface:s plane:0] : [dev newTextureWithDescriptor:d]; }
static uint64_t soma(IOSurfaceRef s) { IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL); const uint8_t *p = IOSurfaceGetBaseAddress(s); size_t b = IOSurfaceGetBytesPerRow(s); uint64_t h = 14695981039346656037ull;
  for (int y = 0; y < H; y++) { const uint64_t *q = (const uint64_t *)(p + y * b); for (int x = 0; x < W / 2; x++) h = (h ^ q[x]) * 1099511628211ull; } IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL); return h; }
static id<MTLRenderCommandEncoder> enc(id<MTLCommandBuffer> c, id<MTLTexture> t, MTLLoadAction l) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor renderPassDescriptor];
  r.colorAttachments[0].texture = t; r.colorAttachments[0].loadAction = l; r.colorAttachments[0].clearColor = MTLClearColorMake(.1, .3, .2, 1); r.colorAttachments[0].storeAction = MTLStoreActionStore; return [c renderCommandEncoderWithDescriptor:r]; }
static void quad(id<MTLRenderCommandEncoder> e, id<MTLRenderPipelineState> p, float x, float y, float w, float h, int cor) {
  struct { float r[4], c[4]; } u = { { x * 2 - 1, y * 2 - 1, w * 2, h * 2 }, { (cor * 37 % 101) / 101.f, (cor * 53 % 97) / 97.f, (cor * 71 % 89) / 89.f, .6f } };
  [e setRenderPipelineState:p]; [e setVertexBytes:&u length:sizeof u atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; }
static void pinta(id<MTLCommandBuffer> c, id<MTLTexture> t, int k, MTLLoadAction l) { id<MTLRenderCommandEncoder> e = enc(c, t, l);
  [e setScissorRect:(MTLScissorRect){ (NSUInteger)(60 + k * 13 % 200), (NSUInteger)(40 + k * 29 % 150), 1300, 700 }]; for (int i = 0; i < 3; i++) quad(e, pb, .02f * (float)((k + i * 5) % 20), .03f * (float)((k * 3 + i) % 15), .7f, .6f, k + i); [e endEncoding]; }
static void le(id<MTLCommandBuffer> c, id<MTLTexture> de, id<MTLTexture> para, id<MTLRenderPipelineState> p, int k, BOOL sc) { id<MTLRenderCommandEncoder> e = enc(c, para, MTLLoadActionLoad);
  if (sc) [e setScissorRect:(MTLScissorRect){ (NSUInteger)(100 + k * 7 % 90), 90, 600, 400 }]; [e setFragmentTexture:de atIndex:0]; [e setVertexTexture:de atIndex:0]; quad(e, p, 0, 0, 1, 1, k); [e endEncoding]; }
int main(int argc, char **argv) { @autoreleasepool { setvbuf(stdout, NULL, _IOLBF, 0); const int so = argc > 1 ? atoi(argv[1]) : -1, quadros = getenv("QUADROS") ? atoi(getenv("QUADROS")) : 60, fora = getenv("FORA") ? (int)strtol(getenv("FORA"), NULL, 0) : 0;
  if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; id<MTLCommandQueue> q = [dev newCommandQueue]; NSError *er = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct O { float4 p [[position]]; float2 t; float4 c; }; struct U { float4 r, c; }; struct A { texture2d<float> t [[id(0)]]; };"
    "vertex O v(uint i [[vertex_id]], constant U &u [[buffer(0)]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4(u.r.xy + c * u.r.zw, 0, 1); o.t = c; o.c = u.c; return o; }"
    "vertex O vt(uint i [[vertex_id]], constant U &u [[buffer(0)]], texture2d<float> t [[texture(0)]]) { float2 c = float2(i & 1, i >> 1); O o; o.p = float4(u.r.xy + c * u.r.zw, 0, 1); o.t = c; o.c = t.read(uint2(300 + i * 50, 300)); return o; }"
    "fragment float4 f(O o [[stage_in]]) { float a = o.c.a * (.3 + .7 * o.t.x); return float4(o.c.rgb * a, a); }"
    "fragment float4 g(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { uint2 p = uint2(o.p.xy); return (t.read(p) + t.read(uint2(p.x + 40, p.y / 2 + 9)) + t.read(uint2(p.x / 2, p.y + 25))) * .32 + float4(.02, 0, .01, .04); }"
    "fragment float4 d(O o [[stage_in]], texture2d<float> t [[texture(0)]]) { uint2 p = uint2(o.p.xy); return t.read(uint2(p.x - 960, p.y)) * .9 + float4(.02, 0, .01, .04); }"
    "fragment float4 a(O o [[stage_in]], constant A &b [[buffer(1)]]) { uint2 p = uint2(o.p.xy); return b.t.read(uint2(p.x / 2 + 30, p.y)) * .8 + .1; }"
    "kernel void k(texture2d<float> t [[texture(0)]], device float4 *o [[buffer(0)]], uint2 p [[thread_position_in_grid]]) { o[p.y * 64 + p.x] = t.read(p * 16 + 100); }"
    "fragment float4 s(O o [[stage_in]], constant float4 *b [[buffer(1)]]) { uint2 p = uint2(o.p.xy) / 32; return b[min(p.y, 31u) * 64 + min(p.x, 63u)]; }" options:nil error:&er]; if (!lib) { NSLog(@"%@", er); return 1; }
  id<MTLRenderPipelineState> (^mk)(NSString *, NSString *, MTLPixelFormat) = ^(NSString *v, NSString *f, MTLPixelFormat x) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [lib newFunctionWithName:v]; p.fragmentFunction = [lib newFunctionWithName:f];
    p.colorAttachments[0].pixelFormat = x; p.colorAttachments[0].blendingEnabled = YES; p.colorAttachments[0].destinationRGBBlendFactor = p.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha; NSError *z = nil; id r = [dev newRenderPipelineStateWithDescriptor:p error:&z]; if (!r) NSLog(@"%@", z); return r; };
  const MTLPixelFormat B = MTLPixelFormatBGRA8Unorm; pb = mk(@"v", @"f", B); pg = mk(@"v", @"g", B); ps = mk(@"v", @"f", MTLPixelFormatBGRA8Unorm_sRGB); pv = mk(@"vt", @"f", B); pab = mk(@"v", @"a", B);
  id<MTLRenderPipelineState> pbuf = mk(@"v", @"s", B), pd = mk(@"v", @"d", B);   // d: le a metade esquerda e pinta a direita, sem sobreposicao (a leitura da propria tela so tem resposta definida assim) pc = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&er];
  id<MTLArgumentEncoder> ae = [[lib newFunctionWithName:@"a"] newArgumentEncoderWithBufferIndex:1]; id<MTLBuffer> ab = [dev newBufferWithLength:ae.encodedLength options:0]; [ae setArgumentBuffer:ab offset:0];
  const char *nome[] = { "5 passadas", "vidro: lida entre passadas", "limpa e depois carrega", "le a si mesma no meio da passada", "le a si mesma desde o inicio", "copia da tela no meio", "copia para a tela no meio", "calculo le a tela", "vista sRGB le e pinta",
    "outra textura da mesma superficie", "textura no vertice", "lista de argumentos", "limpeza sem desenho no meio", "uma passada pequena", "dois envios seguidos", "comeca por copia para a tela", "abandona um envio", "duas telas no mesmo envio", "gravada pela CPU entre quadros", "envio partido por evento", "sorteio" };
  for (int cena = 0; cena < 21; cena++) { if (so >= 0 && so != cena) continue; @autoreleasepool {
    IOSurfaceRef s = surf(), s2 = surf(); id<MTLTexture> t = tex(s, W, H), o = getenv("MESMA") ? t : tex(s, W, H), t2 = tex(s2, W, H), p = tex(NULL, W, H), srgb = [t newTextureViewWithPixelFormat:MTLPixelFormatBGRA8Unorm_sRGB];
    id<MTLBuffer> buf = [dev newBufferWithLength:64 * 64 * 16 options:0]; id<MTLEvent> ev = [dev newEvent]; double gpu = 0, rel = 0; int ng = 0; NSMutableArray *todos = [NSMutableArray new];
    { id<MTLCommandBuffer> c = [q commandBuffer]; [enc(c, t, MTLLoadActionClear) endEncoding]; [enc(c, p, MTLLoadActionClear) endEncoding]; [enc(c, t2, MTLLoadActionClear) endEncoding]; [c commit]; [c waitUntilCompleted]; }
    if (cena == 20) srandom((unsigned)(argc > 2 ? atoi(argv[2]) : 1));
    for (int n = 0; n < (cena == 20 ? quadros : 10); n++) { @autoreleasepool { __block int k = n * 11; __block id<MTLCommandBuffer> c = [q commandBuffer]; void (^P)(void) = ^{ pinta(c, t, k++, MTLLoadActionLoad); };
      switch (cena) {
        case 0: for (int i = 0; i < 5; i++) P(); break;
        case 1: P(); le(c, t, p, pg, k, YES); P(); le(c, p, t, pg, k, YES); le(c, t, p, pg, k, NO); P(); le(c, p, t, pg, k, YES); P(); break;
        case 2: pinta(c, t, k++, MTLLoadActionClear); P(); le(c, t, p, pg, k, YES); P(); P(); break;
        case 3: P(); P(); { id<MTLRenderCommandEncoder> e = enc(c, t, MTLLoadActionLoad); quad(e, pb, .1f, .1f, .5f, .5f, k); [e setFragmentTexture:t atIndex:0]; [e setScissorRect:(MTLScissorRect){ 200, 200, 500, 300 }]; quad(e, pg, 0, 0, 1, 1, k); [e endEncoding]; } P(); break;
        case 4: P(); le(c, t, t, pg, k, YES); P(); P(); break;
        case 5: P(); P(); { id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(50, 60, 0) sourceSize:MTLSizeMake(900, 700, 1) toTexture:p destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(10, 20, 0)]; [b endEncoding]; } P(); le(c, p, t, pg, k, YES); break;
        case 6: P(); le(c, t, p, pg, k, NO); { id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:p sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(50, 60, 0) sourceSize:MTLSizeMake(900, 700, 1) toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(10, 20, 0)]; [b endEncoding]; } P(); P(); break;
        case 7: P(); P(); { id<MTLComputeCommandEncoder> e = [c computeCommandEncoder]; [e setComputePipelineState:pc]; [e setTexture:t atIndex:0]; [e setBuffer:buf offset:0 atIndex:0]; [e dispatchThreads:MTLSizeMake(64, 60, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)]; [e endEncoding]; }
          P(); { id<MTLRenderCommandEncoder> e = enc(c, t, MTLLoadActionLoad); [e setFragmentBuffer:buf offset:0 atIndex:1]; [e setScissorRect:(MTLScissorRect){ 700, 300, 800, 500 }]; quad(e, pbuf, 0, 0, 1, 1, k); [e endEncoding]; } break;
        case 8: P(); le(c, srgb, p, pg, k, YES); P(); { id<MTLRenderCommandEncoder> e = enc(c, srgb, MTLLoadActionLoad); quad(e, ps, .2f, .2f, .5f, .5f, k); [e endEncoding]; } P(); le(c, p, t, pg, k, YES); break;
        case 9: P(); le(c, o, p, pg, k, YES); pinta(c, o, k++, MTLLoadActionLoad); P(); le(c, p, t, pg, k, YES); pinta(c, o, k++, MTLLoadActionLoad); break;
        case 10: P(); le(c, t, p, pv, k, YES); P(); le(c, p, t, pg, k, YES); break;
        case 11: P(); { [ae setTexture:t atIndex:0]; id<MTLRenderCommandEncoder> e = enc(c, p, MTLLoadActionLoad); [e useResource:t usage:MTLResourceUsageRead stages:MTLRenderStageFragment]; [e setFragmentBuffer:ab offset:0 atIndex:1]; quad(e, pab, 0, 0, 1, 1, k); [e endEncoding]; } P(); le(c, p, t, pg, k, YES); break;
        case 12: P(); le(c, t, p, pg, k, NO); [enc(c, t, MTLLoadActionClear) endEncoding]; P(); le(c, p, t, pg, k, YES); P(); break;
        case 13: { id<MTLRenderCommandEncoder> e = enc(c, t, MTLLoadActionLoad); [e setScissorRect:(MTLScissorRect){ (NSUInteger)(100 + n * 40), 100, 64, 64 }]; quad(e, pb, 0, 0, 1, 1, n); [e endEncoding]; } break;
        case 14: P(); P(); { id<MTLCommandBuffer> d = [q commandBuffer]; [c commit]; [todos addObject:c]; pinta(d, t, k++, MTLLoadActionLoad); le(d, t, p, pg, k, YES); le(d, p, t, pg, k, YES); [d commit]; [d waitUntilCompleted]; [todos addObject:d]; } break;
        case 15: { id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:p sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(500, 400, 1) toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(300, 300, 0)]; [b endEncoding]; } P(); P(); le(c, t, p, pg, k, NO); P(); break;
        case 16: P(); { id<MTLCommandBuffer> d = [q commandBuffer]; pinta(d, t, 77, MTLLoadActionLoad); pinta(d, t, 78, MTLLoadActionLoad); } P(); P(); break;
        case 17: P(); pinta(c, t2, k++, MTLLoadActionLoad); P(); le(c, t2, t, pg, k, YES); le(c, t, t2, pg, k, YES); P(); break;
        case 18: { IOSurfaceLock(s, 0, NULL); uint32_t *px = IOSurfaceGetBaseAddress(s); size_t b = IOSurfaceGetBytesPerRow(s) / 4; for (int y = 0; y < 90; y++) for (int x = 0; x < 300; x++) px[(size_t)(y + n * 60 + 100) * b + (size_t)x + 200] = 0xff000000u | (uint32_t)(x * 700 + y * n); IOSurfaceUnlock(s, 0, NULL); } P(); P(); P(); break;
        case 20: for (int m = 2 + (int)(random() % 9); m-- > 0;) { id<MTLTexture> a = random() % 5 ? t : t2, b = random() % 4 ? p : a == t ? t2 : t; const BOOL sc = random() % 3; k = (int)(random() % 900);
          const int op = (int)(random() % 16); if (getenv("DIZ") && n == quadros - 1) fprintf(stderr, "op %d a=%s b=%s sc %d k %d%s\n", op, a == t ? "t" : "t2", b == t ? "t" : b == p ? "p" : "t2", sc, k, (fora >> op) & 1 ? " fora" : ""); if (!((fora >> op) & 1)) switch (op) { case 0: case 1: case 2: case 3: case 4: pinta(c, a, k, MTLLoadActionLoad); break; case 5: case 6: le(c, a, b, pg, k, sc); break; case 7: case 8: le(c, b, a, pg, k, sc); break;
            case 9: pinta(c, a, k, MTLLoadActionClear); break; case 10: { id<MTLRenderCommandEncoder> e = enc(c, a, MTLLoadActionLoad); if (k & 1) quad(e, pb, .1f, .1f, .5f, .5f, k); [e setFragmentTexture:a atIndex:0]; [e setScissorRect:(MTLScissorRect){ 960, (NSUInteger)k / 3, (NSUInteger)(300 + k / 2), 500 }]; quad(e, pd, 0, 0, 1, 1, k); if (k & 2) { [e setScissorRect:(MTLScissorRect){ 0, 0, 900, 700 }]; quad(e, pb, .0f, .2f, .5f, .5f, k); } [e endEncoding]; } break; case 11: [enc(c, a, MTLLoadActionClear) endEncoding]; break; case 12: pinta(c, o, k, MTLLoadActionLoad); break; case 13: le(c, srgb, p, pg, k, sc); break;
            case 14: { id<MTLBlitCommandEncoder> bl = [c blitCommandEncoder]; [bl copyFromTexture:sc ? a : b sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake((NSUInteger)k, 60, 0) sourceSize:MTLSizeMake(700, 500, 1) toTexture:sc ? b : a destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(10, (NSUInteger)k / 3, 0)]; [bl endEncoding]; } break;
            case 15: { id<MTLCommandBuffer> d = [q commandBuffer]; [c commit]; if (sc) [c waitUntilCompleted]; c = d; } break; } } break;
        case 19: P(); P(); [c encodeSignalEvent:ev value:(uint64_t)n * 2 + 1]; P(); le(c, t, p, pg, k, YES); [c encodeWaitForEvent:ev value:(uint64_t)n * 2 + 1]; le(c, p, t, pg, k, YES); P(); break;
      }
      const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (cena != 14) { [c commit]; [todos addObject:c]; } [c waitUntilCompleted]; if (n >= 5) rel += (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0) / 1e6; if (c.error) NSLog(@"cena %d: %@", cena, c.error); if (n >= 5) { gpu += c.GPUEndTime - c.GPUStartTime; ng++; } } }
    if (getenv("DUMP")) { FILE *f = fopen(getenv("DUMP"), "w"); IOSurfaceRef q2[2] = { s, s2 }; for (int z = 0; z < 2; z++) { IOSurfaceLock(q2[z], 1, NULL); for (int y = 0; y < H; y++) fwrite((char *)IOSurfaceGetBaseAddress(q2[z]) + (size_t)y * IOSurfaceGetBytesPerRow(q2[z]), 4, W, f); IOSurfaceUnlock(q2[z], 1, NULL); } fclose(f); }
    printf("%2d %-34s %016llx %016llx\n", cena, nome[cena], soma(s), soma(s2)); fprintf(stderr, "ms %2d %-34s relogio %.2f gpu %.2f\n", cena, nome[cena], rel / ng, gpu / ng * 1e3); CFRelease(s); CFRelease(s2); } } } return 0; }
