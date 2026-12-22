// xevtmovtest: the video track of a movie (.mov / .mp4, read with AVFoundation, samples as stored) through a
// VTDecompressionSession, one MD5 per picture (cropped NV12 / P010 planes) keyed by presentation time.
//   xevtmovtest <movie> ref <out.md5>   Apple's decoder (ours not registered; software if Apple has no hardware one)
//   xevtmovtest <movie> ours <out.md5>  the MD5s of ours (to compare two builds or two switches)
//   LIMIT=<n> stops after n samples; NOMD5=1 leaves the pictures alone and prints the CPU time per picture
//   xevtmovtest <movie> <ref.md5>       with the XeGfx decoders registered (vt/xevt.c): every picture must match
#import <AVFoundation/AVFoundation.h>
#include <CommonCrypto/CommonDigest.h>
#include <VideoToolbox/VideoToolbox.h>
#include <stdio.h>
#include <time.h>
#include <sys/resource.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int32_t NMXVT_Register(int rating);

static NSMutableDictionary<NSNumber *, NSString *> *gGot;
static int gErrs, gN;
static double cpu_ms(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e3 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e3; }
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void out_cb(void *ref, void *src, OSStatus st, VTDecodeInfoFlags fl, CVImageBufferRef img, CMTime pts, CMTime dur)
{
    (void)ref; (void)src; (void)dur;
    if (st) { gErrs++; fprintf(stderr, "frame error %d at %.3f\n", (int)st, CMTimeGetSeconds(pts)); return; }
    if (!img) { if (!(fl & kVTDecodeInfo_FrameDropped)) gErrs++; return; }
    gN++; if (getenv("NOMD5")) return;
    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    const OSType pf = CVPixelBufferGetPixelFormatType(img);
    const size_t b = (pf == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || pf == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange) ? 2 : 1;
    const size_t w = CVPixelBufferGetWidth(img), h = CVPixelBufferGetHeight(img);
    CC_MD5_CTX c; CC_MD5_Init(&c);
    for (int pl = 0; pl < 2; pl++) {
        const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(img, (size_t)pl);
        const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(img, (size_t)pl);
        const size_t rows = pl ? (h + 1) / 2 : h, bytes = (pl ? (w + 1) / 2 * 2 : w) * b;
        for (size_t r = 0; r < rows; r++) CC_MD5_Update(&c, base + r * stride, (CC_LONG)bytes);
    }
    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    uint8_t md[16]; CC_MD5_Final(md, &c);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", md[i]);
    gGot[@(CMTimeGetSeconds(pts))] = [NSString stringWithFormat:@"%zux%zu %s", w, h, hex];
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc < 3) { fprintf(stderr, "usage: xevtmovtest <movie> ref <out.md5> | xevtmovtest <movie> <ref.md5>\n"); return 2; }
        const bool mkref = !strcmp(argv[2], "ref");
        if (mkref && argc < 4) return 2;
        AVURLAsset *asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:@(argv[1])] options:nil];
        AVAssetTrack *track = [asset tracksWithMediaType:AVMediaTypeVideo].firstObject;
        if (!track) { fprintf(stderr, "no video track\n"); return 2; }
        NSError *err = nil;
        AVAssetReader *rd = [AVAssetReader assetReaderWithAsset:asset error:&err];
        AVAssetReaderTrackOutput *out = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:track outputSettings:nil];
        [rd addOutput:out];
        if (![rd startReading]) { fprintf(stderr, "reader: %s\n", rd.error.description.UTF8String); return 2; }
        CMFormatDescriptionRef fmt = (__bridge CMFormatDescriptionRef)track.formatDescriptions.firstObject;
        const FourCharCode cc = CMFormatDescriptionGetMediaSubType(fmt);
        const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fmt);
        CFNumberRef bpc = CMFormatDescriptionGetExtension(fmt, CFSTR("BitsPerComponent"));
        int depth = 8; if (bpc) CFNumberGetValue(bpc, kCFNumberIntType, &depth);
        printf("%c%c%c%c %dx%d, %d-bit\n", cc >> 24, (cc >> 16) & 255, (cc >> 8) & 255, cc & 255, dim.width, dim.height, depth);
        if (!mkref && NMXVT_Register(5000)) { fprintf(stderr, "register failed\n"); return 1; }
        OSType pf = depth > 8 ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        CFNumberRef npf = CFNumberCreate(NULL, kCFNumberSInt32Type, &pf);
        const void *ak[] = { kCVPixelBufferPixelFormatTypeKey }; const void *av[] = { npf };
        CFDictionaryRef attrs = CFDictionaryCreate(NULL, ak, av, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        gGot = [NSMutableDictionary dictionary];
        VTDecompressionOutputCallbackRecord cb = { out_cb, NULL };
        VTDecompressionSessionRef ses = NULL;
        OSStatus st = VTDecompressionSessionCreate(NULL, fmt, NULL, attrs, &cb, &ses);
        if (st) { fprintf(stderr, "VTDecompressionSessionCreate = %d\n", (int)st); return 1; }
        CFBooleanRef hw = NULL;
        VTSessionCopyProperty(ses, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, NULL, &hw);
        printf("decoder: %s, hardware %s\n", mkref ? "Apple" : "XeGfx registered", hw == kCFBooleanTrue ? "yes" : "no");
        int samples = 0; const double t0 = now_ms();
        CMSampleBufferRef sb;
        const int limit = getenv("LIMIT") ? atoi(getenv("LIMIT")) : 0; const double c0 = cpu_ms();
        while ((!limit || samples < limit) && (sb = [out copyNextSampleBuffer])) {
            if (CMSampleBufferGetNumSamples(sb)) {
                st = VTDecompressionSessionDecodeFrame(ses, sb, 0, NULL, NULL);
                if (st) { fprintf(stderr, "DecodeFrame = %d at sample %d\n", (int)st, samples); gErrs++; }
                samples++;
            }
            CFRelease(sb);
        }
        VTDecompressionSessionWaitForAsynchronousFrames(ses);
        const double ms = now_ms() - t0, cpu = cpu_ms() - c0;
        if (getenv("NOMD5")) { printf("%d pictures: %.2f ms each, CPU %.2f ms each, %d errors\n", gN, ms / (gN ? gN : 1), cpu / (gN ? gN : 1), gErrs); return gErrs != 0; }
        VTDecompressionSessionInvalidate(ses); CFRelease(ses);
        NSArray *keys = [gGot.allKeys sortedArrayUsingSelector:@selector(compare:)];
        if (mkref || !strcmp(argv[2], "ours")) {
            NSMutableString *s = [NSMutableString string];
            for (NSNumber *k in keys) [s appendFormat:@"%.6f %@\n", k.doubleValue, gGot[k]];
            [s writeToFile:@(argv[3]) atomically:NO encoding:NSUTF8StringEncoding error:nil];
            printf("%d samples, %lu pictures, %d errors; %.1f ms\n", samples, (unsigned long)keys.count, gErrs, ms);
            return gErrs ? 1 : 0;
        }
        NSString *refs = [NSString stringWithContentsOfFile:@(argv[2]) encoding:NSUTF8StringEncoding error:nil];
        NSMutableDictionary<NSString *, NSString *> *want = [NSMutableDictionary dictionary];
        for (NSString *line in [refs componentsSeparatedByString:@"\n"]) {
            NSArray *f = [line componentsSeparatedByString:@" "];
            if (f.count >= 3) want[f[0]] = [NSString stringWithFormat:@"%@ %@", f[1], f[2]];
        }
        int match = 0, bad = 0;
        for (NSNumber *k in keys) {
            NSString *key = [NSString stringWithFormat:@"%.6f", k.doubleValue];
            if ([want[key] isEqualToString:gGot[k]]) match++;
            else { bad++; if (bad <= 5) printf("  %s: %s, reference %s\n", key.UTF8String, gGot[k].UTF8String, want[key].UTF8String ?: "none"); }
        }
        printf("%d samples, %lu pictures (reference %lu), %d bit-exact, %d different, %d errors; %.1f ms (%.2f ms/picture)\n", samples,
               (unsigned long)keys.count, (unsigned long)want.count, match, bad, gErrs, ms, keys.count ? ms / keys.count : 0);
        return match == (int)want.count && !bad && !gErrs && hw == kCFBooleanTrue ? 0 : 1;
    }
}
