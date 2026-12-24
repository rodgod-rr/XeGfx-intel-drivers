// Rajadas curtas, como uma animacao: a cada 8,33 ms um desenho de tela inteira, e a GPU para ate o proximo. Mede o tempo de execucao na GPU, o relogio
// que ela usou e a energia do pacote, para comparar a politica de relogio (a dica de baixa latencia do Mesa, o reforco da kext).
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/rajada.m -o out/rajada
//   [PLUGIN=<plugin de desenvolvimento: o de uso recusa um Mesa fora do sistema, sem avisar> NVMTL_ICD_LIB=<Mesa em teste> force_guc_low_latency=true NVMTL_PROCESS_ENV=1] out/rajada [segundos=4] [voltas do shader=24; 5 = 3,4 ms a 700 MHz]
#import <Metal/Metal.h>
#include <dlfcn.h>
#include <sys/sysctl.h>
#include <stdatomic.h>
#include <pthread.h>
static id<MTLDevice> D; static id<MTLRenderPipelineState> P; static _Atomic int fim; static double somaF; static int nF;
static NSString *const S = @"#include <metal_stdlib>\nusing namespace metal; struct V{float4 p[[position]];};"
 "vertex V v(uint i[[vertex_id]]){V o; o.p=float4(i==1?3:-1,i==2?3:-1,0,1); return o;}"
 "fragment float4 f(V i[[stage_in]],constant int&n[[buffer(0)]]){float4 c=float4(i.p.xy/2000,.3,1); for(int k=0;k<n;k++) c=fract(sin(c*1.7+float(k))*43.1); return c;}";
static void *relogio(void *x) { (void)x; while (!fim) { char b[256]; size_t z = sizeof b; int a; if (!sysctlbyname("debug.xegfx_freq", b, &z, 0, 0) && sscanf(b, "act %d", &a) == 1 && a > 0) { somaF += a; nF++; } usleep(700); } return 0; }
static double agora(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6; }
static double desenha(id<MTLCommandQueue> q, id<MTLTexture> t, int n) { id<MTLCommandBuffer> cb = [q commandBuffer]; MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
    r.colorAttachments[0].texture = t; r.colorAttachments[0].loadAction = MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r]; [e setRenderPipelineState:P]; [e setFragmentBytes:&n length:4 atIndex:0]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding]; [cb commit]; [cb waitUntilCompleted]; return cb.status == MTLCommandBufferStatusCompleted ? (cb.GPUEndTime - cb.GPUStartTime) * 1e3 : -1; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }
int main(int c, char **v) { @autoreleasepool { const double s = c > 1 ? atof(v[1]) : 4; const int n = c > 2 ? atoi(v[2]) : 24;
    const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1;
    NSError *er = nil; id<MTLLibrary> l = [D newLibraryWithSource:S options:nil error:&er]; if (!l) return puts(er.description.UTF8String), 1;
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:@"f"]; p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    if (!(P = [D newRenderPipelineStateWithDescriptor:p error:&er])) return puts(er.description.UTF8String), 1;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1920 height:1080 mipmapped:NO]; td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> t = [D newTextureWithDescriptor:td]; id<MTLCommandQueue> q = [D newCommandQueue]; desenha(q, t, 1); sleep(1);
    static double x[4096]; int m = 0, ruins = 0; double pri[8]; const double t0 = agora(); double prox = t0; pthread_t th; pthread_create(&th, 0, relogio, 0);
    while (agora() - t0 < s * 1e3 && m < 4096) @autoreleasepool { const double g = desenha(q, t, n); if (g < 0) ruins++; else { if (m < 8) pri[m] = g; x[m++] = g; }
        prox += 1000.0 / 120; const double falta = prox - agora(); if (falta > 0) usleep((useconds_t)(falta * 1e3)); else prox = agora(); }
    fim = 1; pthread_join(th, 0); qsort(x, m, 8, cmp);
    printf("%4d desenhos | GPU mediana %.2f ms (p10 %.2f, p90 %.2f) | 1os: %.1f %.1f %.1f %.1f | relogio ativo medio %.0f MHz | ruins %d\n", m, x[m / 2], x[m / 10], x[m * 9 / 10], pri[0], pri[1], pri[2], pri[3], nF ? somaF / nF : 0, ruins); return ruins != 0; } }
