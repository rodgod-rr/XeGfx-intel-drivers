// xevtenctest: encodes raw frames through VideoToolbox and writes Annex B, or an .mp4 through AVAssetWriter.
//   xevtenctest <h264|h264main|h264base|hevc|hevc10> <in.yuv> <w> <h> <out(.mp4)> <kbit> [frames] [bgra]
// Registers our encoder itself unless XEVT_PLUGIN=1 (then the Metal plugin must have done it: a Metal device is made first).
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <dlfcn.h>
int32_t NMXVT_Register(int rating);
static FILE *gOut; static int gN, gKeys, gErr; static BOOL gHevc;
static void put(const uint8_t *p, size_t n) { fwrite("\0\0\0\1", 1, 4, gOut); fwrite(p, 1, n, gOut); }
static void cb(void *a, void *b, OSStatus st, VTEncodeInfoFlags f, CMSampleBufferRef sb)
{
    if (st || !sb) { gErr++; fprintf(stderr, "picture %d: status %d\n", gN, (int)st); return; }
    CFDictionaryRef at = CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(sb, true), 0);
    if (!CFDictionaryContainsKey(at, kCMSampleAttachmentKey_NotSync)) {
        gKeys++; CMFormatDescriptionRef d = CMSampleBufferGetFormatDescription(sb); size_t c = 0;
        for (size_t i = 0; i == 0 || i < c; i++) { const uint8_t *p; size_t n;
            if (gHevc ? CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(d, i, &p, &n, &c, NULL) : CMVideoFormatDescriptionGetH264ParameterSetAtIndex(d, i, &p, &n, &c, NULL)) break; put(p, n); }
    }
    CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sb); char *p; size_t n; CMBlockBufferGetDataPointer(bb, 0, NULL, &n, &p);
    for (size_t o = 0; o + 4 <= n;) { const uint8_t *q = (uint8_t *)p + o; const size_t l = (size_t)q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3]; put(q + 4, l); o += 4 + l; }
    gN++;
}
int main(int argc, char **argv) { @autoreleasepool {
    if (argc < 7) { fprintf(stderr, "usage: see the head of the source\n"); return 2; }
    NSString *kind = @(argv[1]), *path = @(argv[5]); gHevc = [kind hasPrefix:@"hevc"]; const BOOL ten = [kind isEqual:@"hevc10"];
    const int w = atoi(argv[3]), h = atoi(argv[4]), kbit = atoi(argv[6]), max = argc > 7 ? atoi(argv[7]) : 1 << 30, bps = ten ? 2 : 1; const BOOL bgra = argc > 8;
    if (getenv("XEVT_PLUGIN")) { void *m = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOW); id (*mk)(void) = dlsym(m, "MTLCreateSystemDefaultDevice"); static id dev; dev = mk(); }
    else NMXVT_Register(5000);
    NSString *prof = ten ? (__bridge id)kVTProfileLevel_HEVC_Main10_AutoLevel : gHevc ? (__bridge id)kVTProfileLevel_HEVC_Main_AutoLevel : [kind isEqual:@"h264base"] ? (__bridge id)kVTProfileLevel_H264_Baseline_AutoLevel
        : [kind isEqual:@"h264main"] ? (__bridge id)kVTProfileLevel_H264_Main_AutoLevel : (__bridge id)kVTProfileLevel_H264_High_AutoLevel;
    FILE *in = fopen(argv[2], "rb"); if (!in) { perror(argv[2]); return 1; }
    const OSType pf = ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    NSDictionary *pa = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{} };
    AVAssetWriter *wr; AVAssetWriterInput *wi; AVAssetWriterInputPixelBufferAdaptor *ad; VTCompressionSessionRef vs = NULL;
    if ([path hasSuffix:@".mp4"]) {
        [NSFileManager.defaultManager removeItemAtPath:path error:nil];
        wr = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:path] fileType:AVFileTypeMPEG4 error:nil];
        wi = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:@{ AVVideoCodecKey: gHevc ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264, AVVideoWidthKey: @(w), AVVideoHeightKey: @(h),
            AVVideoCompressionPropertiesKey: @{ AVVideoAverageBitRateKey: @(kbit * 1000), AVVideoProfileLevelKey: prof } }];
        ad = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:wi sourcePixelBufferAttributes:nil];
        [wr addInput:wi]; [wr startWriting]; [wr startSessionAtSourceTime:kCMTimeZero];
    } else {
        gOut = fopen(argv[5], "wb");
        OSStatus r = VTCompressionSessionCreate(NULL, w, h, gHevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264, (__bridge CFDictionaryRef)@{ (id)kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder: @YES }, NULL, NULL, cb, NULL, &vs);
        if (r) { fprintf(stderr, "session %d\n", (int)r); return 1; }
        VTSessionSetProperty(vs, kVTCompressionPropertyKey_ProfileLevel, (__bridge CFTypeRef)prof); VTSessionSetProperty(vs, kVTCompressionPropertyKey_AverageBitRate, (__bridge CFTypeRef)@(kbit * 1000));
        VTSessionSetProperty(vs, kVTCompressionPropertyKey_MaxKeyFrameInterval, (__bridge CFTypeRef)@30);
        CFStringRef id_ = NULL; VTSessionCopyProperty(vs, kVTCompressionPropertyKey_EncoderID, NULL, &id_); printf("encoder: %s\n", id_ ? [(__bridge id)id_ UTF8String] : "?");
    }
    VTPixelTransferSessionRef tr = NULL; if (bgra) VTPixelTransferSessionCreate(NULL, &tr);
    int n = 0; double t0 = CFAbsoluteTimeGetCurrent(), enc = 0;
    for (; n < max; n++) {
        CVPixelBufferRef pb; CVPixelBufferCreate(NULL, w, h, pf, (__bridge CFDictionaryRef)pa, &pb); CVPixelBufferLockBaseAddress(pb, 0); BOOL ok = YES;
        for (int p = 0; p < 2; p++) for (int y = 0; y < (p ? h / 2 : h) && ok; y++) ok = fread((char *)CVPixelBufferGetBaseAddressOfPlane(pb, p) + y * CVPixelBufferGetBytesPerRowOfPlane(pb, p), bps, w, in) == (size_t)w;
        CVPixelBufferUnlockBaseAddress(pb, 0);
        if (!ok) { CVPixelBufferRelease(pb); break; }
        CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        if (bgra) { CVPixelBufferRef b; CVPixelBufferCreate(NULL, w, h, kCVPixelFormatType_32BGRA, (__bridge CFDictionaryRef)pa, &b); VTPixelTransferSessionTransferImage(tr, pb, b); CVPixelBufferRelease(pb); pb = b; }
        const double t = CFAbsoluteTimeGetCurrent();
        if (wr) { while (!wi.readyForMoreMediaData && wr.status == AVAssetWriterStatusWriting) usleep(500); if (![ad appendPixelBuffer:pb withPresentationTime:CMTimeMake(n, 30)]) { NSLog(@"append: %@", wr.error); return 1; } }
        else { OSStatus r = VTCompressionSessionEncodeFrame(vs, pb, CMTimeMake(n, 30), kCMTimeInvalid, n == 7 ? (__bridge CFDictionaryRef)@{ (id)kVTEncodeFrameOptionKey_ForceKeyFrame: @YES } : NULL, NULL, NULL); if (r) { printf("encode %d: %d\n", n, (int)r); return 1; } }
        enc += CFAbsoluteTimeGetCurrent() - t; CVPixelBufferRelease(pb);
    }
    if (wr) { [wi markAsFinished]; dispatch_semaphore_t s = dispatch_semaphore_create(0); [wr finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(s); }]; dispatch_semaphore_wait(s, DISPATCH_TIME_FOREVER);
        printf("%d pictures to %s, status %ld %s\n", n, argv[5], (long)wr.status, wr.error.description.UTF8String ?: ""); return wr.status == AVAssetWriterStatusCompleted ? 0 : 1; }
    VTCompressionSessionCompleteFrames(vs, kCMTimeInvalid); VTCompressionSessionInvalidate(vs); CFRelease(vs); fclose(gOut);
    printf("%d in, %d out, %d keys, %d errors, %.2f ms/encode call\n", n, gN, gKeys, gErr, enc / n * 1000); (void)t0;
    return gN == n && !gErr ? 0 : 1;
} }
