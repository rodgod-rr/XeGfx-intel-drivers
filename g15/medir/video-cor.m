// Conversao de cor de video do QuartzCore (a mesma do WindowServer), num processo separado: um CARenderer desenha um IOSurface 420v numa
// textura comum. O tempo por passada e os shaders saem do passtime do plugin.
//   NVMTL_PROCESS_ENV=1 [PLUGIN=...] [ESCALA=0.7] [MATRIZ=709|601|2020] [COR=p3|tela|srgb|2020] out/video-cor
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
int main(void) { @autoreleasepool { setvbuf(stdout, NULL, _IOLBF, 0); if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
  id<MTLDevice> dev = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) dev = d; if (!dev) return 1; id<MTLCommandQueue> q = [dev newCommandQueue];
  double es = getenv("ESCALA") ? atof(getenv("ESCALA")) : 0.717; int W = 1280, H = 720, w = W * es, h = H * es;
  NSDictionary *at = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{}, (id)kCVPixelBufferMetalCompatibilityKey: @YES }; CVPixelBufferRef pb = NULL;
  if (CVPixelBufferCreate(NULL, W, H, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, (__bridge CFDictionaryRef)at, &pb)) return 1;
  CVPixelBufferLockBaseAddress(pb, 0); for (int p = 0; p < 2; p++) { uint8_t *b = CVPixelBufferGetBaseAddressOfPlane(pb, p); size_t s = CVPixelBufferGetBytesPerRowOfPlane(pb, p); for (int y = 0; y < H >> p; y++) for (int x = 0; x < W; x++) b[y * s + x] = 16 + (x * 7 + y * 13 + (x ^ y)) % 200; } CVPixelBufferUnlockBaseAddress(pb, 0);
  const char *m = getenv("MATRIZ") ?: "709"; int k = atoi(m);
  CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, k == 601 ? kCVImageBufferYCbCrMatrix_ITU_R_601_4 : k == 2020 ? kCVImageBufferYCbCrMatrix_ITU_R_2020 : kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, k == 2020 ? kCVImageBufferColorPrimaries_ITU_R_2020 : kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO]; d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; d.storageMode = MTLStorageModePrivate; id<MTLTexture> t = [dev newTextureWithDescriptor:d];
  const char *co = getenv("COR") ?: "p3"; CGColorSpaceRef cs = !strcmp(co, "tela") ? CGDisplayCopyColorSpace(CGMainDisplayID()) : CGColorSpaceCreateWithName(!strcmp(co, "srgb") ? kCGColorSpaceSRGB : !strcmp(co, "2020") ? kCGColorSpaceITUR_2020 : kCGColorSpaceDisplayP3);
  CARenderer *r = [CARenderer rendererWithMTLTexture:t options:@{ kCARendererColorSpace: (__bridge id)cs, kCARendererMetalCommandQueue: q }];
  [CATransaction begin]; [CATransaction setDisableActions:YES]; CALayer *l = [CALayer layer]; l.frame = CGRectMake(0, 0, w, h); l.contents = (__bridge id)CVPixelBufferGetIOSurface(pb); l.contentsGravity = kCAGravityResize; r.layer = l; r.bounds = l.frame; [CATransaction commit]; [CATransaction flush];
  FILE *f = fopen("/tmp/nvmtl-passtime-request", "w"); if (f) { fprintf(f, "4000 pixels pid %d", getpid()); fclose(f); } printf("pid %d %dx%d\n", getpid(), w, h);
  for (int i = 0; i < 40; i++) @autoreleasepool { [r beginFrameAtTime:CACurrentMediaTime() timeStamp:NULL]; [r addUpdateRect:r.bounds]; [r render]; [r endFrame]; usleep(8000); }
  id<MTLBuffer> o = [dev newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared]; id<MTLCommandBuffer> c = [q commandBuffer]; id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
  [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1) toBuffer:o destinationOffset:0 destinationBytesPerRow:w * 4 destinationBytesPerImage:w * h * 4]; [b endEncoding]; [c commit]; [c waitUntilCompleted];
  uint64_t x = 1469598103934665603ull; const uint32_t *p = o.contents; for (int i = 0; i < w * h; i++) x = (x ^ p[i]) * 1099511628211ull; printf("soma %016llx meio %08x\n", x, p[w * h / 2 + w / 2]); if (getenv("SAIDA")) [[NSData dataWithBytes:p length:w * h * 4] writeToFile:@(getenv("SAIDA")) atomically:NO]; } }
