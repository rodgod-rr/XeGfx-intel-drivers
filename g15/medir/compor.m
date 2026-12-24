// compor [segundos=8]: compoe, com o CoreAnimation (CARenderer) e o plugin Metal, quadros 1920x1080 parecidos com os do WindowServer
// (fundo, janelas com sombra, textos, transparencia em grupo e uma janela mudando de escala) e separa CPU de GPU por quadro.
// Amostra as proprias pilhas com ITIMER_PROF: nao usa spindump, stackshot nem sample.
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <pthread.h>
#import <objc/runtime.h>
// GPU: cada command buffer do CoreAnimation, do commit ao aviso de fim e o tempo dentro da GPU
static NSLock *lk; static double gT, gE; static int gN; static IMP ocommit;
static void mcommit(id<MTLCommandBuffer> cb, SEL _c) { double t = CACurrentMediaTime();
    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) { double e = CACurrentMediaTime(); [lk lock]; gT += b.GPUEndTime - b.GPUStartTime; gE += e - t; gN++; [lk unlock]; }];
    ((void (*)(id, SEL))ocommit)(cb, _c); }
// relogio de parede da thread principal (USR1 a cada 1 ms): mostra tambem onde ela espera
#define NW 12000
static void *wm[NW][40]; static int wn[NW]; static _Atomic int nw;
static void parede(int s) { int i = nw++; if (i < NW) wn[i] = backtrace(wm[i], 40); }
#define NA 20000
static void *am[NA][40]; static int an[NA]; static _Atomic int na;
static void prof(int s) { int i = na++; if (i < NA) an[i] = backtrace(am[i], 40); }
static double cpu(void) { struct rusage r; getrusage(RUSAGE_SELF, &r); return (r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1e3 + (r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1e3; }
static CALayer *janela(CGRect f, int i, BOOL grupo) {
    CALayer *j = [CALayer layer]; j.frame = f; j.cornerRadius = 12; j.backgroundColor = [NSColor colorWithWhite:0.95 alpha:grupo ? 0.8 : 1].CGColor;
    j.shadowOpacity = 0.5; j.shadowRadius = 30; j.shadowOffset = CGSizeMake(0, -12);
    for (int k = 0; k < 12; k++) { CATextLayer *t = [CATextLayer layer]; t.frame = CGRectMake(20, 20 + k * 40, f.size.width - 40, 30); t.fontSize = 18; t.string = [NSString stringWithFormat:@"Janela %d linha %d texto de teste da composicao", i, k];
        t.foregroundColor = NSColor.blackColor.CGColor; [j addSublayer:t]; }
    if (grupo) { j.opacity = 0.9; j.allowsGroupOpacity = YES; } return j; }
int main(int c, char **v) { @autoreleasepool {
    const char *plug = getenv("PLUGIN"); if (plug && !dlopen(plug, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
    double seg = c > 1 ? atof(v[1]) : 8; void *w[4]; backtrace(w, 4);
    id<MTLDevice> d = MTLCreateSystemDefaultDevice(); for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x;   // a RTX pode ser a padrao
 printf("GPU %s\n", d.name.UTF8String);
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1920 height:1080 mipmapped:NO]; td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tx[3]; for (int i = 0; i < 3; i++) tx[i] = [d newTextureWithDescriptor:td];
    id<MTLCommandQueue> q = [d newCommandQueue]; lk = [NSLock new];
    Method mm = class_getInstanceMethod(object_getClass([q commandBuffer]), @selector(commit)); ocommit = method_setImplementation(mm, (IMP)mcommit);
    pthread_t prin = pthread_self(); BOOL soParede = c > 2 && !strcmp(v[2], "parede"); __block volatile BOOL on = NO;
    CARenderer *r = [CARenderer rendererWithMTLTexture:tx[0] options:@{kCARendererMetalCommandQueue: q}];
    CALayer *raiz = [CALayer layer]; raiz.frame = CGRectMake(0, 0, 1920, 1080); raiz.backgroundColor = NSColor.darkGrayColor.CGColor;
    CAGradientLayer *g = [CAGradientLayer layer]; g.frame = raiz.bounds; g.colors = @[(id)NSColor.blueColor.CGColor, (id)NSColor.purpleColor.CGColor]; [raiz addSublayer:g];
    for (int i = 0; i < 5; i++) [raiz addSublayer:janela(CGRectMake(80 + i * 160, 60 + i * 60, 900, 600), i, i & 1)];
    CALayer *m = janela(CGRectMake(400, 200, 900, 600), 9, YES); [raiz addSublayer:m];
    r.layer = raiz; r.bounds = raiz.bounds; [CATransaction flush];
    double t00 = CACurrentMediaTime(), ini = 0, enc = 0, esp = 0, gpu = 0, c0 = 0; int n = 0, k = 0; NSMutableArray *T = [NSMutableArray new];
    while (!ini || CACurrentMediaTime() - ini < seg) { @autoreleasepool {
        if (!ini && k > 200) { printf("aquecimento (200 quadros, com a 1a compilacao): %.1f s\n", CACurrentMediaTime() - t00); ini = CACurrentMediaTime(); c0 = cpu(); n = 0; enc = esp = gpu = 0; [lk lock]; gT = gE = gN = 0; [lk unlock];
            if (soParede) { signal(SIGUSR1, parede); on = YES; [NSThread detachNewThreadWithBlock:^{ while (on) { pthread_kill(prin, SIGUSR1); usleep(1000); } }]; }
            else { signal(SIGPROF, prof); struct itimerval it = {{0, 1000}, {0, 1000}}; setitimer(ITIMER_PROF, &it, 0); } }
        double s = 0.3 + 0.7 * fabs(sin(k++ * 0.05)); [CATransaction begin]; [CATransaction setDisableActions:YES]; m.transform = CATransform3DMakeScale(s, s, 1); m.position = CGPointMake(960, 200 + 400 * s); [CATransaction commit];
        double a = CACurrentMediaTime(); [r setDestination:tx[k % 3]]; [r beginFrameAtTime:a timeStamp:NULL]; [r addUpdateRect:raiz.bounds]; [r render]; [r endFrame];
        double b = CACurrentMediaTime(); id<MTLCommandBuffer> cb = [q commandBuffer]; [cb commit]; [cb waitUntilCompleted]; double e = CACurrentMediaTime();
        enc += b - a; esp += e - b; gpu += cb.GPUEndTime - cb.GPUStartTime; n++; if (ini) [T addObject:@((e - a) * 1000)]; } }
    on = NO; usleep(5000); struct itimerval z = {0}; setitimer(ITIMER_PROF, &z, 0); double tc = cpu() - c0, dur = CACurrentMediaTime() - ini; [T sortUsingSelector:@selector(compare:)];
    printf("%d quadros, %.1f/s | por quadro: total %.2f ms (mediana %.2f, p95 %.2f) = CoreAnimation+plugin %.2f + fim da GPU %.2f | CPU do processo %.2f ms\n", n, n / dur, dur * 1000 / n, [T[n / 2] doubleValue], [T[n * 95 / 100] doubleValue], enc * 1000 / n, esp * 1000 / n, tc / n);
    printf("GPU: %.1f command buffers por quadro | dentro da GPU %.2f ms por quadro | soma commit->aviso %.2f ms por quadro\n", (double)gN / n, gT * 1000 / n, gE * 1000 / n);
    if (soParede) { memcpy(am, wm, sizeof wm); memcpy(an, wn, sizeof wn); na = MIN((int)nw, NW); }
    NSCountedSet *fo = [NSCountedSet new], *pl = [NSCountedSet new]; int tot = MIN(na, NA);
    for (int i = 0; i < tot; i++) { NSMutableSet *vis = [NSMutableSet new]; BOOL pri = YES;
        for (int j = 2; j < an[i]; j++) { Dl_info f; if (!dladdr(am[i][j], &f) || !f.dli_fname) continue; NSString *im = @(f.dli_fname).lastPathComponent; NSString *nm = [NSString stringWithFormat:@"%@ %s", im, f.dli_sname ?: "?"];
            if ([im isEqual:@"libsystem_platform.dylib"] && j == 2) continue; if (pri) { [fo addObject:nm]; pri = NO; }
            if ([im hasPrefix:@"NVMTL"] || [im hasPrefix:@"libvulkan_intel"] || [im hasPrefix:@"libdrm"] || [im isEqual:@"QuartzCore"] || [im isEqual:@"libsystem_kernel.dylib"]) if (![vis containsObject:nm]) { [vis addObject:nm]; [pl addObject:nm]; } } }
    void (^top)(NSString *, NSCountedSet *, int) = ^(NSString *t, NSCountedSet *s, int mx) { printf("-- %s (%d amostras)\n", t.UTF8String, tot); int i = 0;
        for (NSString *n in [s.allObjects sortedArrayUsingComparator:^(id x, id y) { return [@([s countForObject:y]) compare:@([s countForObject:x])]; }]) { if (i++ >= mx) break; printf("%5.1f%%  %s\n", 100.0 * [s countForObject:n] / tot, [n substringToIndex:MIN(n.length, 110)].UTF8String); } };
    top(@"onde a CPU esta (folha)", fo, 22); top(@"inclusivo", pl, 45);
} return 0; }
