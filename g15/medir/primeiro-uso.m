// Quanto custa o PRIMEIRO uso da GPU num app, etapa por etapa: relogio, CPU, kernel e memoria. Processo novo a cada rodada.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/primeiro-uso.m -o out/primeiro-uso && out/primeiro-uso     (PAUSA=n: fica n s vivo no fim, para o vmmap)
#import <Metal/Metal.h>
#include <sys/resource.h>
#include <mach/mach.h>
static double t(clockid_t c) { return clock_gettime_nsec_np(c) / 1e6; }
static double k(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return u.ru_stime.tv_sec * 1e3 + u.ru_stime.tv_usec / 1e3; }
static double mb(void) { task_vm_info_data_t i; mach_msg_type_number_t n = TASK_VM_INFO_COUNT; task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&i, &n); return i.phys_footprint / 1048576.0; }
static double a, c, s, m; static void ini(void) { a = t(CLOCK_UPTIME_RAW); c = t(CLOCK_PROCESS_CPUTIME_ID); s = k(); m = mb(); }
static void fim(const char *n) { printf("%-26s %7.1f ms | CPU %6.1f (kernel %6.1f) | memoria %+7.1f MB\n", n, t(CLOCK_UPTIME_RAW) - a, t(CLOCK_PROCESS_CPUTIME_ID) - c, k() - s, mb() - m); ini(); }
int main(void) { @autoreleasepool { ini(); const double t0 = a, m0 = m; NSError *e = nil;
    id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; fim("achar a GPU"); if (!d) return 1;
    id<MTLCommandQueue> q = [d newCommandQueue]; fim("fila");
    id<MTLBuffer> b = [d newBufferWithLength:4096 options:0]; (void)b; fim("buffer de 4 KB");
    id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; vertex float4 v(uint i [[vertex_id]]) { return float4(i&1?3:-1, i&2?3:-1, 0, 1); } fragment float4 f() { return 0.5; }" options:nil error:&e]; fim("biblioteca de shaders");
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:@"f"]; p.colorAttachments[0].pixelFormat = 80; fim("funcoes");
    id<MTLRenderPipelineState> r = [d newRenderPipelineStateWithDescriptor:p error:&e]; fim("1o pipeline");
    p.colorAttachments[0].pixelFormat = 70; (void)[d newRenderPipelineStateWithDescriptor:p error:&e]; fim("2o pipeline");
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:512 height:512 mipmapped:NO]; td.usage = 5; td.storageMode = 2; id<MTLTexture> x = [d newTextureWithDescriptor:td]; fim("textura");
    for (int i = 0; i < 2; i++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = x; rp.colorAttachments[0].loadAction = 2; rp.colorAttachments[0].storeAction = 1;
        id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLRenderCommandEncoder> en = [cb renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:r]; [en drawPrimitives:3 vertexStart:0 vertexCount:3]; [en endEncoding]; [cb commit]; [cb waitUntilCompleted]; fim(i ? "2o desenho" : "1o desenho"); }
    printf("TOTAL %.0f ms | memoria %.0f MB | GPU %s\n", t(CLOCK_UPTIME_RAW) - t0, mb() - m0, d.name.UTF8String); fflush(stdout); if (getenv("PAUSA")) sleep(atoi(getenv("PAUSA"))); } return 0; }
