// Confere o contador de passadas repetidas (plugin/nvmtl_dup.h) com o CoreAnimation: um grupo translucido parado (passada a parte) e uma
// camada ao lado. modo 0: nada muda, tudo tem de repetir; 1: so a camada de fora anda, o grupo repete e a tela nao; 2: o grupo muda, so o fundo pintado antes dele repete. (23/12: 177, 59 e 59 de 180, "no maximo".)
//   clang -fobjc-arc -framework Metal -framework QuartzCore -framework Foundation -framework CoreGraphics g15/medir/repetidas.m -o out/repetidas
//   NVMTL_PROCESS_ENV=1 PLUGIN=... out/repetidas <modo>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(int c, char **v) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
    const int modo = c > 1 ? atoi(v[1]) : 0; enum { W = 1200, H = 800 }; id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1;
    FILE *f = fopen("/tmp/nvmtl-passtime-request", "w"); fprintf(f, "4000 pixels pid %d", getpid()); fclose(f); id<MTLCommandQueue> q = [d newCommandQueue];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; td.usage = 5; td.storageMode = MTLStorageModePrivate; id<MTLTexture> t = [d newTextureWithDescriptor:td];
    CARenderer *r = [CARenderer rendererWithMTLTexture:t options:@{ kCARendererMetalCommandQueue: q }];
    [CATransaction begin]; [CATransaction setDisableActions:YES]; CALayer *raiz = [CALayer layer], *g = [CALayer layer], *fora = [CALayer layer]; raiz.frame = CGRectMake(0, 0, W, H);
    CAGradientLayer *fundo = [CAGradientLayer layer]; fundo.frame = raiz.bounds; fundo.colors = @[(__bridge id)CGColorGetConstantColor(kCGColorWhite), (__bridge_transfer id)CGColorCreateSRGB(.2, .3, .8, 1)]; [raiz addSublayer:fundo];
    g.frame = CGRectMake(100, 100, 600, 500); g.opacity = .6; for (int i = 0; i < 4; i++) { CALayer *l = [CALayer layer]; l.frame = CGRectMake(40 * i, 30 * i, 400, 350); l.cornerRadius = 20; l.backgroundColor = CGColorCreateSRGB(.2 * i, .5, .3, .8); [g addSublayer:l]; }
    fora.frame = CGRectMake(750, 100, 200, 200); fora.backgroundColor = CGColorCreateSRGB(1, .2, .2, 1); [raiz addSublayer:g]; [raiz addSublayer:fora];
    r.layer = raiz; r.bounds = CGRectMake(0, 0, W, H); [CATransaction commit]; [CATransaction flush];
    for (int i = 0; i < 60; i++) @autoreleasepool { [CATransaction begin]; [CATransaction setDisableActions:YES]; if (modo == 1) fora.position = CGPointMake(850 + i, 200); if (modo == 2) ((CALayer *)g.sublayers[1]).position = CGPointMake(240 + i, 205); [CATransaction commit]; [CATransaction flush];
        [r beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL]; [r addUpdateRect:r.bounds]; [r render]; [r endFrame]; id<MTLCommandBuffer> b = [q commandBuffer]; [b commit]; [b waitUntilCompleted]; usleep(4000); }
    printf("%d\n", getpid()); } return 0; }
