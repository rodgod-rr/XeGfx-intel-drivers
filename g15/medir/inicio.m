// Do commit ate a GPU comecar: quanto e o caminho do driver e quanto e espera por trabalho de outro processo.
//   clang -fobjc-arc -O2 -Wno-deprecated-declarations -framework Metal -framework Foundation -framework IOSurface g15/medir/inicio.m -o out/inicio
//   out/inicio [amostras=60] [us de trabalho do outro processo=6000]
// Cenas: sozinho, com a GPU parada antes por 0 a 50 ms; e com outro processo ("app") que acabou de entregar um desenho
// longo, lendo a imagem dele (a espera e obrigatoria) ou outra imagem (so disputa da GPU).
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <spawn.h>
#include <mach-o/dyld.h>
extern char **environ;
static id<MTLDevice> D; static id<MTLCommandQueue> Q; static id<MTLRenderPipelineState> P;
static NSString *const S = @"#include <metal_stdlib>\nusing namespace metal; struct V{float4 p[[position]];};"
 "vertex V v(uint i[[vertex_id]]){V o; o.p=float4(i==1?3:-1,i==2?3:-1,0,1); return o;}"
 "fragment float4 f(V i[[stage_in]],texture2d<float> t[[texture(0)]],constant int&n[[buffer(0)]]){float4 c=t.read(uint2(i.p.xy)%uint2(t.get_width(),t.get_height()));"
 "for(int k=0;k<n;k++) c=fract(sin(c*1.7+float(k))*43.1); return c;}";
static IOSurfaceRef sup(int w, int h) { return IOSurfaceCreate((__bridge CFDictionaryRef)@{ @"IOSurfaceWidth": @(w), @"IOSurfaceHeight": @(h), @"IOSurfaceBytesPerElement": @4, @"IOSurfacePixelFormat": @((int)'BGRA'), @"IOSurfaceIsGlobal": @YES }); }
static id<MTLTexture> tex(IOSurfaceRef s) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:IOSurfaceGetWidth(s) height:IOSurfaceGetHeight(s) mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; return [D newTextureWithDescriptor:d iosurface:s plane:0]; }
static id<MTLCommandBuffer> desenha(id<MTLTexture> alvo, id<MTLTexture> le, int n) { id<MTLCommandBuffer> cb = [Q commandBuffer]; MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
    r.colorAttachments[0].texture = alvo; r.colorAttachments[0].loadAction = MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r]; [e setRenderPipelineState:P]; [e setFragmentTexture:le atIndex:0]; [e setFragmentBytes:&n length:4 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; return cb; }
static int prepara(void) { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1;
    NSError *er = nil; id<MTLLibrary> l = [D newLibraryWithSource:S options:nil error:&er]; if (!l) return puts(er.description.UTF8String), 1; Q = [D newCommandQueue];
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:@"f"];
    p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm; P = [D newRenderPipelineStateWithDescriptor:p error:&er]; return P ? 0 : (puts(er.description.UTF8String), 1); }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }
static double *ini, *roda, *acorda, *sobra, *dele; static int M;
static double gs; static void mede(int i, id<MTLCommandBuffer> cb) { const double t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; [cb commit]; [cb waitUntilCompleted]; const double f = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6;
    gs = cb.GPUStartTime * 1e3; ini[i] = gs - t; roda[i] = (cb.GPUEndTime - cb.GPUStartTime) * 1e3; acorda[i] = f - cb.GPUEndTime * 1e3; }
static void diz(const char *n) { qsort(ini, M, 8, cmp); qsort(roda, M, 8, cmp); qsort(acorda, M, 8, cmp);
    printf("%-34s commit->comeca %.2f (p90 %.2f) | executa %.2f | fim->acorda %.2f ms\n", n, ini[M / 2], ini[M * 9 / 10], roda[M / 2], acorda[M / 2]); fflush(stdout); }
int main(int c, char **v) { @autoreleasepool { setvbuf(stdout, NULL, _IOLBF, 0); if (prepara()) return 1;
    if (c == 4 && !strcmp(v[1], "app")) { IOSurfaceRef s = IOSurfaceLookup(atoi(v[2])); if (!s) return 2; id<MTLTexture> t = tex(s), o = tex(sup(1280, 720)); const double alvo = atoi(v[3]) / 1e3; int n = 8;
        for (int i = 0; i < 12; i++) @autoreleasepool { id<MTLCommandBuffer> cb = desenha(t, o, n); [cb commit]; [cb waitUntilCompleted]; const double ms = (cb.GPUEndTime - cb.GPUStartTime) * 1e3; n = MAX(1, MIN(20000, (int)(n * MIN(4, alvo / MAX(ms, .01))))); }
        char b = 'p'; write(1, &b, 1); while (read(0, &b, 1) == 1) @autoreleasepool { id<MTLCommandBuffer> cb = desenha(t, o, n); [cb commit]; [cb waitUntilScheduled]; write(1, &b, 1); [cb waitUntilCompleted]; double h[2] = { cb.GPUStartTime * 1e3, cb.GPUEndTime * 1e3 }; write(1, h, sizeof h); } return 0; }
    M = c > 1 ? atoi(v[1]) : 60; const char *w = c > 2 ? v[2] : "6000"; ini = calloc(M, 8); roda = calloc(M, 8); acorda = calloc(M, 8); sobra = calloc(M, 8); dele = calloc(M, 8);
    IOSurfaceRef sa = sup(1280, 720), sb = sup(1280, 720), sp = sup(1920, 1080); id<MTLTexture> ta = tex(sa), tb = tex(sb), tela = tex(sp);
    const int g[] = { 0, 1, 4, 8, 16, 50 }; char nome[80];
    for (int k = 0; k < 6; k++) { for (int i = 0; i < M; i++) @autoreleasepool { if (g[k]) usleep(g[k] * 1000); mede(i, desenha(tela, tb, 1)); } snprintf(nome, sizeof nome, "sozinho, GPU parada %d ms antes", g[k]); diz(nome); }
    int pe[2], ps[2]; pipe(pe); pipe(ps); char eu[1024]; uint32_t z = sizeof eu; _NSGetExecutablePath(eu, &z); char id[16]; snprintf(id, 16, "%u", IOSurfaceGetID(sa));
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa); posix_spawn_file_actions_adddup2(&fa, pe[0], 0); posix_spawn_file_actions_adddup2(&fa, ps[1], 1); posix_spawn_file_actions_addclose(&fa, pe[1]); posix_spawn_file_actions_addclose(&fa, ps[0]);
    char *av[] = { eu, "app", id, (char *)w, NULL }; pid_t p; if (posix_spawn(&p, eu, &fa, NULL, av, environ)) return 1; char b; close(pe[0]); close(ps[1]); if (read(ps[0], &b, 1) != 1) return puts("app falhou"), 1;
    for (int k = 0; k < 2; k++) { for (int i = 0; i < M; i++) @autoreleasepool { usleep(12000); write(pe[1], "x", 1); read(ps[0], &b, 1); mede(i, desenha(tela, k ? tb : ta, 1)); const double meu = gs; double h[2]; read(ps[0], h, sizeof h); dele[i] = h[1] - h[0]; sobra[i] = meu - h[1]; } diz(k ? "app ocupado, le OUTRA imagem" : "app ocupado, le a imagem DELE"); qsort(sobra, M, 8, cmp); qsort(dele, M, 8, cmp);
        printf("    trabalho do app %.2f ms; comecei %.2f ms depois de ele acabar (menor %.2f; negativo = antes do fim)\n", dele[M / 2], sobra[M / 2], sobra[0]); }
    close(pe[1]); return 0; } }
