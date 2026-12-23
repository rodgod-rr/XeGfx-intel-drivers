// Quem le o proprio alvo de verdade tem de continuar lendo (NVMTL_LIVE_READS). Cenas sorteadas do Core Animation, com modos de mistura, mascaras,
// sombras e cantos, num alvo comum e numa IOSurface; e passadas sorteadas em Metal que misturam shaders que so declaram o alvo com outros que o
// usam por [[color(0)]] ou por textura. Imprime a soma de cada imagem: a saida tem de ser igual com 0 e 1. As passadas conferem tambem contra a CPU.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework QuartzCore -framework IOSurface -framework CoreGraphics g15/medir/le-alvo.m -o out/le-alvo
//   NVMTL_PROCESS_ENV=1 NVMTL_LIVE_READS=0|1 PLUGIN=<binario> out/le-alvo [ca|metal] [cenas] [semente]
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
static unsigned sd = 7; static unsigned rr(unsigned n) { return (unsigned)rand_r(&sd) % n; } static double rf(void) { return rr(1000) / 1000.0; }
static id<MTLDevice> d; static id<MTLCommandQueue> q;
static unsigned long long soma(id<MTLTexture> t, NSUInteger W, NSUInteger H, uint32_t *copia) {
  id<MTLBuffer> o = [d newBufferWithLength:W * H * 4 options:0]; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
  [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, H, 1) toBuffer:o destinationOffset:0 destinationBytesPerRow:W * 4 destinationBytesPerImage:W * H * 4];
  [b endEncoding]; [c commit]; [c waitUntilCompleted]; if (c.error) printf("erro %s\n", c.error.description.UTF8String);
  unsigned long long s = 1469598103934665603ull; const uint32_t *p = o.contents; for (NSUInteger i = 0; i < W * H; i++) s = (s ^ p[i]) * 1099511628211ull; if (copia) memcpy(copia, p, W * H * 4); return s; }
static id<MTLTexture> alvo(NSUInteger W, NSUInteger H, int surf, MTLPixelFormat f) {
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:W height:H mipmapped:NO]; td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
  if (!surf) { td.storageMode = MTLStorageModePrivate; return [d newTextureWithDescriptor:td]; }
  IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{ (id)kIOSurfaceWidth: @(W), (id)kIOSurfaceHeight: @(H), (id)kIOSurfaceBytesPerElement: @4, (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA') });
  id<MTLTexture> t = [d newTextureWithDescriptor:td iosurface:s plane:0]; CFRelease(s); return t; }
static void ca(int cenas) {
  NSArray *mis = @[ @"multiplyBlendMode", @"screenBlendMode", @"overlayBlendMode", @"darkenBlendMode", @"lightenBlendMode", @"colorDodgeBlendMode", @"differenceBlendMode", @"plusLighter", @"plusDarker", @"softLightBlendMode", @"copy", @"destOut", @"sourceAtop", @"xor" ];
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CGContextRef g = CGBitmapContextCreate(NULL, 300, 200, 8, 0, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
  for (int i = 0; i < 40; i++) { CGContextSetRGBFillColor(g, i / 40.0, .5, 1 - i / 40.0, i % 3 ? 1 : .4); CGContextFillRect(g, CGRectMake(i * 7, i * 4, 60, 40)); } CGImageRef im = CGBitmapContextCreateImage(g);
  for (int k = 0; k < cenas; k++) @autoreleasepool { const NSUInteger W = 700 + rr(500), H = 520 + rr(300); id<MTLTexture> t = alvo(W, H, k & 1, MTLPixelFormatBGRA8Unorm);
    CARenderer *r = [CARenderer rendererWithMTLTexture:t options:@{ kCARendererColorSpace: (__bridge id)cs, kCARendererMetalCommandQueue: q }];
    [CATransaction begin]; [CATransaction setDisableActions:YES]; CALayer *raiz = [CALayer layer]; raiz.frame = CGRectMake(0, 0, W, H); const int n = 3 + rr(8);
    for (int i = 0; i < n; i++) { CALayer *l = [CALayer layer]; const BOOL inteira = i < 2 || !rr(4);
      l.frame = inteira ? CGRectMake(0, 0, W - rr(60), H - rr(60)) : CGRectMake(rr(400), rr(300), 40 + rr(500), 40 + rr(300)); if (rr(3) == 0) l.contents = (__bridge id)im;
      else { CGColorRef c = CGColorCreateSRGB(rf(), rf(), rf(), rr(2) ? 1 : rf()); l.backgroundColor = c; CGColorRelease(c); }
      if (i && rr(2)) l.compositingFilter = mis[rr((unsigned)mis.count)]; if (!rr(4)) l.cornerRadius = 5 + rr(30); if (!rr(4)) l.opacity = (float)rf(); if (!rr(5)) { l.shadowOpacity = .6f; l.shadowRadius = 3 + rr(12); }
      if (!rr(5)) { CALayer *m = [CALayer layer]; m.frame = CGRectMake(10, 10, 200, 160); m.contents = (__bridge id)im; l.mask = m; } if (!rr(5)) l.masksToBounds = YES;
      if (!rr(4)) { CALayer *f = [CALayer layer]; f.frame = CGRectMake(rr(100), rr(100), 150, 90); f.contents = (__bridge id)im; if (rr(2)) f.compositingFilter = mis[rr((unsigned)mis.count)]; [l addSublayer:f]; } [raiz addSublayer:l]; }
    r.layer = raiz; r.bounds = CGRectMake(0, 0, W, H); [CATransaction commit]; [CATransaction flush];
    for (int v = 0; v < 2; v++) { [r beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL]; [r addUpdateRect:v ? CGRectMake(rr(200), rr(200), 300, 200) : r.bounds]; [r render]; [r endFrame]; }
    id<MTLCommandBuffer> c = [q commandBuffer]; [c commit]; [c waitUntilCompleted]; uint32_t *px = malloc(W * H * 4); printf("ca %d %lux%lu %016llx\n", k, W, H, soma(t, W, H, px));
    if (getenv("GRAVA")) { char f[300]; snprintf(f, sizeof f, "%s/%d.raw", getenv("GRAVA"), k); FILE *o = fopen(f, "wb"); if (o) { const uint32_t c[2] = { (uint32_t)W, (uint32_t)H }; fwrite(c, 4, 2, o); fwrite(px, 4, W * H, o); fclose(o); } } free(px); } }
static int metal(int cenas) { NSError *e = nil; id<MTLLibrary> L = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nstruct V { float4 p [[position]]; float4 c [[flat]]; };\n"
  "vertex V v(uint i [[vertex_id]], constant float4 *r [[buffer(0)]]) { float2 k = float2(i & 1, i >> 1); return { float4(mix(r[0].xy, r[0].zw, k), 0, 1), r[1] }; }\n"
  "constant bool usa [[function_constant(0)]];\n"
  "fragment float4 so(V i [[stage_in]]) { return i.c; }\n"
  "fragment float4 declara(V i [[stage_in]], float4 d [[color(0)]], texture2d<float> t [[texture(3)]], constant int &z [[buffer(0)]]) { float4 a = d; float4 b = t.read(uint2(i.p.xy)); float4 o = i.c; if (usa) o = z == 1 ? a.bgra : b.gbra; return o; }\n"
  "fragment float4 troca(V i [[stage_in]], float4 d [[color(0)]]) { return float4(d.gbr, 1) * 0.5 + i.c * 0.5; }\n"
  "fragment float4 textura(V i [[stage_in]], texture2d<float> t [[texture(3)]]) { return float4(t.read(uint2(i.p.xy)).brg, 1) * 0.5 + i.c * 0.5; }\n"
  options:nil error:&e]; if (!L) { puts(e.description.UTF8String); return 1; }
  id<MTLRenderPipelineState> P[5]; for (int i = 0; i < 5; i++) { MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [L newFunctionWithName:@"v"]; pd.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    MTLFunctionConstantValues *k = [MTLFunctionConstantValues new]; bool u = i == 4; [k setConstantValue:&u type:MTLDataTypeBool atIndex:0];
    pd.fragmentFunction = i == 1 || i == 4 ? [L newFunctionWithName:@"declara" constantValues:k error:&e] : [L newFunctionWithName:@[ @"so", @"", @"troca", @"textura" ][i]]; P[i] = [d newRenderPipelineStateWithDescriptor:pd error:&e]; if (!P[i]) { puts(e.description.UTF8String); return 1; } }
  int ruins = 0; enum { W = 640, H = 512, G = 64 }; uint32_t *img = malloc(W * H * 4), *esp = malloc(W * H * 4);
  // Cada passada muda ladrilhos diferentes, cada um uma vez so: o que um desenho le do alvo e sempre o que havia antes da passada, a unica leitura que o Metal garante.
  for (int k = 0; k < cenas; k++) @autoreleasepool { id<MTLTexture> t = alvo(W, H, k & 1, MTLPixelFormatBGRA8Unorm); id<MTLCommandBuffer> c = [q commandBuffer]; float cor[H / G][W / G][4]; const int np = 2 + rr(5);
    for (int y = 0; y < H / G; y++) for (int x = 0; x < W / G; x++) { cor[y][x][0] = .25f; cor[y][x][1] = .5f; cor[y][x][2] = .75f; cor[y][x][3] = 1; }
    for (int p = 0; p < np; p++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new]; rp.colorAttachments[0].texture = t; rp.colorAttachments[0].loadAction = p ? MTLLoadActionLoad : MTLLoadActionClear; rp.colorAttachments[0].clearColor = MTLClearColorMake(.25, .5, .75, 1);
      id<MTLRenderCommandEncoder> r = [c renderCommandEncoderWithDescriptor:rp]; uint8_t feito[H / G][W / G] = { 0 }; const int antes = rr(2); int um = 1 + rr(2); if (antes && p) [r setFragmentTexture:t atIndex:3];
      const int nd = 1 + rr(30); for (int i = 0; i < nd; i++) { const int x = rr(W / G), y = rr(H / G); if (feito[y][x]) continue; feito[y][x] = 1; int s = p ? (int)rr(5) : 0; if ((s == 3 || s == 4) && !p) s = 0;
        [r setRenderPipelineState:P[s]]; if (p && (s == 1 || s == 3 || s == 4) && (!antes || !rr(3))) [r setFragmentTexture:t atIndex:3]; [r setFragmentBytes:&um length:4 atIndex:0];
        const float f[8] = { x * 2.f * G / W - 1, 1 - y * 2.f * G / H, (x + 1) * 2.f * G / W - 1, 1 - (y + 1) * 2.f * G / H, rr(5) / 4.f, rr(5) / 4.f, rr(5) / 4.f, 1 }; [r setVertexBytes:f length:32 atIndex:0];
        [r drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; float *o = cor[y][x], a[4]; memcpy(a, o, 16); const float *n = f + 4;
        if (s < 2) memcpy(o, n, 16); else if (s == 2) { o[0] = a[1] * .5f + n[0] * .5f; o[1] = a[2] * .5f + n[1] * .5f; o[2] = a[0] * .5f + n[2] * .5f; o[3] = 1; }
        else if (s == 3) { o[0] = a[2] * .5f + n[0] * .5f; o[1] = a[0] * .5f + n[1] * .5f; o[2] = a[1] * .5f + n[2] * .5f; o[3] = 1; }
        else if (um == 1) { o[0] = a[2]; o[1] = a[1]; o[2] = a[0]; o[3] = a[3]; } else { o[0] = a[1]; o[1] = a[2]; o[2] = a[0]; o[3] = a[3]; } }
      [r endEncoding]; }
    [c commit]; [c waitUntilCompleted]; const unsigned long long s = soma(t, W, H, img); int mal = 0, px = -1, py = -1;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { const float *o = cor[y / G][x / G]; const uint32_t v = img[y * W + x]; const int ch[4] = { v >> 16 & 255, v >> 8 & 255, v & 255, v >> 24 }; for (int i = 0; i < 4; i++) if (fabsf(ch[i] - o[i] * 255) > np + 1) { if (!mal++) { px = x; py = y; } break; } }
    if (mal) { ruins++; printf("metal %d ERRADA %d pixels, primeiro %d,%d %08x\n", k, mal, px, py, img[py * W + px]); } printf("metal %d %016llx\n", k, s); }
  printf("metal: %d cenas erradas\n", ruins); free(img); free(esp); return ruins != 0; }
int main(int n, char **v) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; q = [d newCommandQueue]; const int k = n > 2 ? atoi(v[2]) : 60; int r = 0; if (n > 3) sd = (unsigned)atoi(v[3]);
  if (n < 2 || !strcmp(v[1], "ca")) ca(k); if (n < 2 || !strcmp(v[1], "metal")) r = metal(k); return r; } }
