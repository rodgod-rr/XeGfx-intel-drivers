// Quem espera o desenho de uma janela, o app ou a tela? Dois processos: este desenha numa IOSurface como o Core Animation faz num app
// (commit, espera "entregue", manda para o outro), e uma copia dele chamada WindowServer le com a GPU e confere cada ponto. O desenho
// passa antes por uma cor errada e demora, entao ler cedo demais aparece. Erro = pontos do quadro errado.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework IOSurface g15/medir/dois-processos.m -o out/dois-processos
//   . <xegfx-build>/out-dev/copia/env.sh; out/dois-processos [quadros=300] [carga=200] [nome da superficie]
// APP=0|1|2 e TELA=0|1: NVMTL_READER_WAITS de cada lado (2 = o app nao espera nem com a tela sem avisar: tem de dar erro).
// CPU=1: o proprio app le pela CPU logo depois do "entregue"; com DIRETO=1 ele pede sem passar pelo caminho da tela, e ai tem de dar 0. FILA2=1: le com outra fila do mesmo app. MORRE=1: o app some no meio.
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
extern char **environ;
enum { W = 1600, H = 1000, N = 3 };
struct msg { uint32_t sid, n; };
struct rep { uint32_t bad; float us; };
static id<MTLDevice> D; static id<MTLCommandQueue> Q, Q2; static id<MTLComputePipelineState> K; static id<MTLRenderPipelineState> R, G;
// o plugin olha quem pede o "entregue": com este nome e o Core Animation mandando a janela para a tela; direto do main pode ser uma leitura
__attribute__((noinline, visibility("default"))) void CABackingStoreGetFrontTexture(id<MTLCommandBuffer> b) { [b waitUntilScheduled]; __asm__ volatile(""); }
static double agora(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e3; }
static NSString *const S = @"#include <metal_stdlib>\nusing namespace metal; struct V{float4 p[[position]];}; static uint cor(uint2 q,uint n){return ((q.x*7u+q.y*13u+n*37u)&255u)|(((q.x^q.y)+n*91u)&255u)<<8|((n*53u)&255u)<<16|0xff000000u;}"
 "vertex V v(uint i[[vertex_id]]){V o; o.p=float4(i==1?3:-1,i==2?3:-1,0,1); return o;}"
 "fragment float4 g(V i[[stage_in]],constant uint2&k[[buffer(0)]]){float a=i.p.x*.001; for(uint j=0;j<k.y;j++) a=fract(sin(a*12.9898+float(j))*43758.5453); return float4(a,1-a,a*.5,1);}"
 "fragment float4 f(V i[[stage_in]],constant uint2&k[[buffer(0)]]){uint c=cor(uint2(i.p.xy),k.x); return float4(c&255,(c>>8)&255,(c>>16)&255,(c>>24)&255)/255;}"
 "kernel void c(texture2d<float,access::read> t[[texture(0)]],constant uint2&k[[buffer(0)]],device atomic_uint&e[[buffer(1)]],uint2 q[[thread_position_in_grid]]){uint4 p=uint4(round(t.read(q)*255)); uint v=p.x|p.y<<8|p.z<<16|p.w<<24; if(v!=cor(q,k.x)) atomic_fetch_add_explicit(&e,1,memory_order_relaxed);}";
static id<MTLTexture> tex(IOSurfaceRef s, MTLTextureUsage u) { MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; d.usage = u; d.storageMode = MTLStorageModeManaged; return [D newTextureWithDescriptor:d iosurface:s plane:0]; }
static int prepara(void) { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
  for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1; Q = [D newCommandQueue]; Q2 = [D newCommandQueue]; NSError *e;
  id<MTLLibrary> l = [D newLibraryWithSource:S options:nil error:&e]; if (!l) return puts(e.description.UTF8String), 1; K = [D newComputePipelineStateWithFunction:[l newFunctionWithName:@"c"] error:&e];
  MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
  p.fragmentFunction = [l newFunctionWithName:@"f"]; R = [D newRenderPipelineStateWithDescriptor:p error:&e]; p.fragmentFunction = [l newFunctionWithName:@"g"]; G = [D newRenderPipelineStateWithDescriptor:p error:&e]; return !(K && R && G); }
static uint32_t confere(id<MTLCommandQueue> q, id<MTLTexture> t, uint32_t n, float *us) { id<MTLBuffer> e = [D newBufferWithLength:16 options:MTLResourceStorageModeShared]; *(uint32_t *)e.contents = 0; uint32_t k[2] = { n, 0 };
  id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLComputeCommandEncoder> x = [c computeCommandEncoder]; [x setComputePipelineState:K]; [x setTexture:t atIndex:0]; [x setBytes:k length:8 atIndex:0]; [x setBuffer:e offset:0 atIndex:1]; [x dispatchThreads:MTLSizeMake(W, H, 1) threadsPerThreadgroup:MTLSizeMake(16, 8, 1)]; [x endEncoding];
  const double a = agora(); [c commit]; if (us) *us = agora() - a; [c waitUntilCompleted]; return c.status == MTLCommandBufferStatusCompleted ? *(uint32_t *)e.contents : ~0u; }
static uint32_t cor(uint32_t x, uint32_t y, uint32_t n) { return ((x * 7 + y * 13 + n * 37) & 255) | (((x ^ y) + n * 91) & 255) << 8 | ((n * 53) & 255) << 16 | 0xff000000u; }
static int tela(void) { if (prepara()) return 1; NSMutableDictionary *T = [NSMutableDictionary new]; struct msg m; char ok = 1; write(4, &ok, 1);
  while (read(3, &m, sizeof m) == sizeof m) @autoreleasepool { id<MTLTexture> t = T[@(m.sid)]; if (!t) { IOSurfaceRef s = IOSurfaceLookup(m.sid); if (!s) return 2; t = T[@(m.sid)] = tex(s, MTLTextureUsageShaderRead); CFRelease(s); }
    struct rep r; r.bad = confere(Q, t, m.n, &r.us); if (write(4, &r, sizeof r) != sizeof r) return 0; } return 0; }
int main(int c, char **v) { @autoreleasepool { signal(SIGPIPE, SIG_IGN); if (c > 1 && !strcmp(v[1], "tela")) return tela();
  const int nq = c > 1 ? atoi(v[1]) : 300; const uint32_t carga = c > 2 ? atoi(v[2]) : 200; NSString *nome = c > 3 ? @(v[3]) : @"CA Whippet Drawable"; const char *app = getenv("APP") ?: "0", *tl = getenv("TELA") ?: "0";
  NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:[NSString stringWithFormat:@"dois-%d", getpid()]], *bin = [dir stringByAppendingPathComponent:@"WindowServer"]; [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]; [NSFileManager.defaultManager copyItemAtPath:NSProcessInfo.processInfo.arguments[0] toPath:bin error:nil];
  int ida[2], volta[2]; pipe(ida); pipe(volta); posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa); posix_spawn_file_actions_adddup2(&fa, ida[0], 13); posix_spawn_file_actions_adddup2(&fa, volta[1], 14); posix_spawn_file_actions_addclose(&fa, ida[1]); posix_spawn_file_actions_addclose(&fa, volta[0]); posix_spawn_file_actions_adddup2(&fa, 13, 3); posix_spawn_file_actions_adddup2(&fa, 14, 4);
  setenv("NVMTL_READER_WAITS", tl, 1); pid_t p; char *a[] = { (char *)bin.UTF8String, "tela", 0 }; if (posix_spawn(&p, bin.UTF8String, &fa, 0, a, environ)) return puts("nao abriu a tela"), 1; close(ida[0]); close(volta[1]);
  setenv("NVMTL_READER_WAITS", app, 1); if (prepara()) return 1; char ok; if (read(volta[0], &ok, 1) != 1) return puts("a tela nao respondeu"), 1; [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
  IOSurfaceRef s[N]; id<MTLTexture> t[N]; for (int i = 0; i < N; i++) { s[i] = IOSurfaceCreate((CFDictionaryRef)@{ (id)kIOSurfaceWidth:@(W), (id)kIOSurfaceHeight:@(H), (id)kIOSurfaceBytesPerElement:@4, (id)kIOSurfaceBytesPerRow:@(W * 4), (id)kIOSurfacePixelFormat:@('BGRA'), (id)kIOSurfaceName:nome, @"IOSurfaceIsGlobal":@YES }); t[i] = tex(s[i], MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead); }
  const int cpu = getenv("CPU") != 0, fila = getenv("FILA2") != 0, morre = getenv("MORRE") != 0; int maus = 0, mcpu = 0, mfila = 0; double envio = 0, leit = 0, maior = 0, gpu = 0;
  for (int n = 0; n < nq; n++) @autoreleasepool { const int i = n % N; uint32_t k[2] = { (uint32_t)n, carga }; id<MTLCommandBuffer> b = [Q commandBuffer]; MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor renderPassDescriptor]; d.colorAttachments[0].texture = t[i]; d.colorAttachments[0].loadAction = MTLLoadActionClear; d.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 1, 1); d.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> x = [b renderCommandEncoderWithDescriptor:d]; [x setFragmentBytes:k length:8 atIndex:0]; [x setRenderPipelineState:G]; [x drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [x setRenderPipelineState:R]; [x drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [x endEncoding];
    const double e0 = agora(); [b commit]; if (getenv("DIRETO")) [b waitUntilScheduled]; else CABackingStoreGetFrontTexture(b); if (n > 5) envio += agora() - e0; struct msg m = { IOSurfaceGetID(s[i]), (uint32_t)n }; write(ida[1], &m, sizeof m);
    if (morre && n == nq - 1) { printf("app some com o quadro %d no ar\n", n); fflush(stdout); kill(getpid(), SIGKILL); }
    if (cpu) { IOSurfaceLock(s[i], kIOSurfaceLockReadOnly, 0); const uint8_t *q = IOSurfaceGetBaseAddress(s[i]); const size_t l = IOSurfaceGetBytesPerRow(s[i]); int e = 0; for (int y = H - 1; y >= 0; y -= 9) for (int X = 0; X < W; X += 7) { const uint8_t *z = q + y * l + X * 4; if ((z[2] | z[1] << 8 | z[0] << 16 | (uint32_t)z[3] << 24) != cor(X, y, n)) e++; } IOSurfaceUnlock(s[i], kIOSurfaceLockReadOnly, 0); mcpu += e > 0; }
    if (fila) mfila += confere(Q2, t[i], n, 0) > 0;
    struct rep r; if (read(volta[0], &r, sizeof r) != sizeof r) return puts("a tela caiu"), 1; maus += r.bad > 0; if (n > 5) { leit += r.us; if (r.us > maior) maior = r.us; } [b waitUntilCompleted]; if (n > 5) gpu += (b.GPUEndTime - b.GPUStartTime) * 1e6; if (b.status != MTLCommandBufferStatusCompleted) return puts("ERRO na GPU"), 1; }
  close(ida[1]); int st; waitpid(p, &st, 0); const double q = nq > 6 ? nq - 6 : 1; printf("app %s tela %s | quadros errados na tela %d de %d", app, tl, maus, nq); if (cpu) printf(", na leitura pela CPU %d", mcpu); if (fila) printf(", na outra fila %d", mfila);
  printf(" | GPU %.2f ms | app preso no envio %.2f ms | tela presa no envio %.2f ms (maior %.2f)\n", gpu / q / 1e3, envio / q / 1e3, leit / q / 1e3, maior / 1e3); return maus || mfila; } }
