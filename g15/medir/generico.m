// O shader generico do CoreAnimation contra o especializado (xe-live, segundo numero, bit 2; aqui OPCAO=1 liga CA_DISABLE_GENERIC_SHADERS no
// proprio processo). Uma cena com cantos, sombras, grupos, misturas, desfoque e matriz de cor; imprime o tempo e a soma de cada quadro.
//   clang -fobjc-arc -framework Metal -framework QuartzCore -framework Foundation -framework CoreGraphics g15/medir/generico.m -o out/generico
//   NVMTL_PROCESS_ENV=1 PLUGIN=... [OPCAO=1] out/generico <arquivo com os pixels do 1o e do ultimo quadro>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
enum { W = 1200, H = 800, N = 6, Q = 24 };
int main(int c, char **v) { @autoreleasepool {
    const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
    const char *(*nome)(unsigned) = dlsym(RTLD_DEFAULT, "CAGetDebugOptionEnvVariableName"); void (*poe)(unsigned, bool) = dlsym(RTLD_DEFAULT, "CASetDebugOption");
    if (getenv("OPCAO")) { unsigned i = 0; while (i < 256 && !(nome(i) && !strcmp(nome(i), "CA_DISABLE_GENERIC_SHADERS"))) i++; if (i == 256) { puts("sem a opcao"); return 1; } poe(i, true); }
    id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1;
    id<MTLCommandQueue> q = [d newCommandQueue]; MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
    td.usage = 5; td.storageMode = MTLStorageModePrivate; id<MTLTexture> t = [d newTextureWithDescriptor:td];
    CARenderer *r = [CARenderer rendererWithMTLTexture:t options:@{ kCARendererMetalCommandQueue: q }]; id<MTLBuffer> b = [d newBufferWithLength:W * H * 4 options:0];
    FILE *f = c > 1 ? fopen(v[1], "w") : NULL; NSArray *mist = @[@"multiplyBlendMode", @"screenBlendMode", @"overlayBlendMode", @"softLightBlendMode", @"differenceBlendMode", @"luminosityBlendMode"];
    for (int cena = 0; cena < N; cena++) {
        [CATransaction begin]; [CATransaction setDisableActions:YES]; CALayer *raiz = [CALayer layer]; raiz.frame = CGRectMake(0, 0, W, H);
        CAGradientLayer *fundo = [CAGradientLayer layer]; fundo.frame = raiz.bounds; fundo.colors = @[(__bridge_transfer id)CGColorCreateSRGB(.9, .4, .1, 1), (__bridge_transfer id)CGColorCreateSRGB(.1, .3, .8, 1)]; [raiz addSublayer:fundo];
        for (int i = 0; i < 6; i++) { CALayer *g = [CALayer layer], *a = [CALayer layer], *s = [CALayer layer]; g.frame = CGRectMake(40 + 180 * i, 60 + 40 * cena, 300, 420); a.frame = CGRectMake(10, 10, 200, 260); s.frame = CGRectMake(60, 90, 220, 300);
            CGColorRef k1 = CGColorCreateSRGB(.15 * i, .8 - .1 * cena, .5, .8), k2 = CGColorCreateSRGB(.9, .15 * i, .2 * (cena % 5), .6); a.backgroundColor = k1; s.backgroundColor = k2; CGColorRelease(k1); CGColorRelease(k2);
            [g addSublayer:a]; [g addSublayer:s];
            if (cena == 1) { g.cornerRadius = 40; g.cornerCurve = kCACornerCurveContinuous; g.masksToBounds = YES; g.opacity = .7; }
            if (cena == 2) { g.shadowOpacity = .8; g.shadowRadius = 18; g.shadowOffset = CGSizeMake(0, -9); g.opacity = .85; }
            if (cena == 3) g.compositingFilter = mist[i];
            if (cena >= 4) { id bl = [NSClassFromString(@"CAFilter") performSelector:@selector(filterWithType:) withObject:cena == 4 ? @"gaussianBlur" : @"colorSaturate"]; if (cena == 4) [bl setValue:@(4 + 5 * i) forKey:@"inputRadius"]; else [bl setValue:@(.4 * i) forKey:@"inputAmount"]; g.filters = @[bl]; g.allowsGroupOpacity = YES; g.opacity = .9; }
            [raiz addSublayer:g]; }
        r.layer = raiz; r.bounds = raiz.bounds; [CATransaction commit]; [CATransaction flush]; double pior = 0, fim = 0; uint64_t soma1 = 0, soma = 0;
        for (int k = 0; k < Q; k++) @autoreleasepool { const double t0 = CACurrentMediaTime(); [r beginFrameAtTime:t0 timeStamp:NULL]; [r addUpdateRect:raiz.bounds]; [r render]; [r endFrame];
            id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder];
            [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, H, 1) toBuffer:b destinationOffset:0 destinationBytesPerRow:W * 4 destinationBytesPerImage:W * H * 4];
            [e endEncoding]; [cb commit]; [cb waitUntilCompleted]; const double ms = (CACurrentMediaTime() - t0) * 1e3; pior = MAX(pior, ms); fim = ms;
            const uint64_t *w = b.contents; soma = 1469598103934665603ull; for (int i = 0; i < W * H / 2; i++) soma = (soma ^ w[i]) * 1099511628211ull; if (!k) soma1 = soma;
            if (f && (!k || k == Q - 1)) fwrite(b.contents, 1, W * H * 4, f); if (k < Q - 2) usleep(8000); else if (k == Q - 2) usleep(400000); }
        printf("cena %d: pior quadro %6.1f ms, ultimo %5.1f ms, soma %016llx -> %016llx%s\n", cena, pior, fim, soma1, soma, ""); }
    if (f) fclose(f); } return 0; }
