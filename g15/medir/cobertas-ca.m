// O corte das camadas cobertas com os shaders verdadeiros do QuartzCore: um CARenderer desenha camadas do tamanho da janela, umas sobre as outras.
//   NVMTL_PROCESS_ENV=1 NVMTL_COVERED=0|1 PLUGIN=... cobertas-ca     (a soma tem de ser a mesma)
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; } enum { W = 1339, H = 851 };
  id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1; id<MTLCommandQueue> q = [d newCommandQueue];
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO]; td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate; id<MTLTexture> t = [d newTextureWithDescriptor:td];
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CARenderer *r = [CARenderer rendererWithMTLTexture:t options:@{ kCARendererColorSpace: (__bridge id)cs, kCARendererMetalCommandQueue: q }];
  CGContextRef g = CGBitmapContextCreate(NULL, W, H, 8, 0, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little); for (int i = 0; i < 60; i++) { CGContextSetRGBFillColor(g, i / 60.0, .5, 1 - i / 60.0, 1); CGContextFillRect(g, CGRectMake(i * 22, i * 14, 300, 200)); } id im = (__bridge_transfer id)CGBitmapContextCreateImage(g);
  [CATransaction begin]; [CATransaction setDisableActions:YES]; CALayer *raiz = [CALayer layer]; raiz.frame = CGRectMake(0, 0, W, H);
  for (int i = 0; i < 8; i++) { CALayer *l = [CALayer layer]; l.frame = CGRectMake(0, 0, W, H); if (i % 3 == 1) l.contents = im; else l.backgroundColor = CGColorCreateSRGB(.1 * i, .4, .9 - .1 * i, i % 3 == 0 ? 1 : .5); if (i == 6) l.opacity = .7; [raiz addSublayer:l]; }
  r.layer = raiz; r.bounds = CGRectMake(0, 0, W, H); [CATransaction commit]; [CATransaction flush];
  for (int i = 0; i < 20; i++) @autoreleasepool { [CATransaction begin]; [CATransaction setDisableActions:YES]; for (CALayer *l in raiz.sublayers) l.zPosition = i % 2 ? 0 : .001 * [raiz.sublayers indexOfObject:l]; [CATransaction commit]; [CATransaction flush]; [r beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL]; [r addUpdateRect:r.bounds]; [r render]; [r endFrame]; usleep(5000); }
  id<MTLBuffer> o = [d newBufferWithLength:W * H * 4 options:0]; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> b = [c blitCommandEncoder]; [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(W,H,1) toBuffer:o destinationOffset:0 destinationBytesPerRow:W*4 destinationBytesPerImage:0]; [b endEncoding]; [c commit]; [c waitUntilCompleted];
  unsigned long long s = 1469598103934665603ull; const uint32_t *p = o.contents; for (int i = 0; i < W * H; i++) s = (s ^ p[i]) * 1099511628211ull; printf("soma %016llx meio %08x\n", s, p[W * H / 2 + W / 2]);
} return 0; }
