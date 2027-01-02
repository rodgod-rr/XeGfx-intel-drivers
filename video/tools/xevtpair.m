// xevtpair: two videos decoded at the same time in one process, and a session that starts between key pictures (issue 66).
//   xevtpair pair <a.mov> <b.mov> [rounds]   each picture against the same file decoded alone: 0 wrong, 0 errors
//   xevtpair middle <a.mov> <first> <last>   samples first..last, no key picture among them: every one must be an error
//   xevtpair middle <a.mov> <first> <last> recovery   the same, with a recovery point in front: every one must be a picture
// XEVT_PLUGIN=1: the installed decoder, registered by the Metal plugin, instead of the one built in here.
#import <AVFoundation/AVFoundation.h>
#import <Metal/Metal.h>
#include <CommonCrypto/CommonDigest.h>
#include <VideoToolbox/VideoToolbox.h>
#include <pthread.h>
#include <stdio.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int32_t NMXVT_Register(int rating);

typedef struct { NSMutableArray *samples; CMVideoFormatDescriptionRef fmt; NSMutableDictionary<NSNumber *, NSString *> *solo; } Movie;
typedef struct { __unsafe_unretained NSMutableDictionary<NSNumber *, NSString *> *got; int errs, pics; bool hw; } Run;

static void out_cb(void *ref, void *src, OSStatus st, VTDecodeInfoFlags fl, CVImageBufferRef img, CMTime pts, CMTime dur)
{
    (void)src; (void)dur; (void)fl; Run *r = ref;
    if (st || !img) { r->errs++; return; }
    r->pics++;
    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    const OSType pf = CVPixelBufferGetPixelFormatType(img);
    const size_t b = (pf == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || pf == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange) ? 2 : 1;
    const size_t w = CVPixelBufferGetWidth(img), h = CVPixelBufferGetHeight(img);
    CC_SHA256_CTX c; CC_SHA256_Init(&c);
    for (size_t pl = 0; pl < 2; pl++) {
        const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(img, pl); const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(img, pl);
        for (size_t y = 0; y < (pl ? (h + 1) / 2 : h); y++) CC_SHA256_Update(&c, base + y * stride, (CC_LONG)((pl ? (w + 1) / 2 * 2 : w) * b));
    }
    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    uint8_t md[32]; CC_SHA256_Final(md, &c);
    r->got[@(CMTimeGetSeconds(pts))] = [NSString stringWithFormat:@"%016llx", *(unsigned long long *)md];
}

static Movie load(const char *path)
{
    Movie m = { [NSMutableArray array], NULL, nil };
    AVURLAsset *as = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:@(path)] options:nil];
    AVAssetTrack *t = [as tracksWithMediaType:AVMediaTypeVideo].firstObject; if (!t) { fprintf(stderr, "no video track in %s\n", path); exit(2); }
    AVAssetReader *rd = [AVAssetReader assetReaderWithAsset:as error:nil];
    AVAssetReaderTrackOutput *o = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:t outputSettings:nil];
    [rd addOutput:o]; if (![rd startReading]) { fprintf(stderr, "cannot read %s\n", path); exit(2); }
    CMSampleBufferRef sb;
    while ((sb = [o copyNextSampleBuffer])) { if (CMSampleBufferGetNumSamples(sb)) [m.samples addObject:(__bridge id)sb]; CFRelease(sb); }
    m.fmt = (CMVideoFormatDescriptionRef)CFRetain(CMSampleBufferGetFormatDescription((__bridge CMSampleBufferRef)m.samples[0]));
    return m;
}

// the sample with a recovery point (SEI, payload 6: recovery_frame_cnt 0, exact_match 1) in front of its slices
static CMSampleBufferRef with_recovery(CMSampleBufferRef sb)
{
    static const uint8_t sei[] = { 0, 0, 0, 5, 0x06, 0x06, 0x01, 0xC4, 0x80 };
    CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sb); const size_t n = CMBlockBufferGetDataLength(bb); size_t all = n + sizeof sei;
    uint8_t *p = malloc(all); memcpy(p, sei, sizeof sei); CMBlockBufferCopyDataBytes(bb, 0, n, p + sizeof sei);
    CMBlockBufferRef nb = NULL; CMSampleBufferRef ns = NULL; CMSampleTimingInfo ti; CMSampleBufferGetSampleTimingInfo(sb, 0, &ti);
    CMBlockBufferCreateWithMemoryBlock(NULL, p, all, kCFAllocatorMalloc, NULL, 0, all, 0, &nb);
    CMSampleBufferCreateReady(NULL, nb, CMSampleBufferGetFormatDescription(sb), 1, 1, &ti, 1, &all, &ns); CFRelease(nb); return ns;
}

static Run decode(const Movie *m, NSUInteger first, NSUInteger last, bool recovery)
{
    NSMutableDictionary *got = [NSMutableDictionary dictionary]; Run r = { got, 0, 0, false }; CFRetain((__bridge CFTypeRef)got);
    VTDecompressionOutputCallbackRecord cb = { out_cb, &r }; VTDecompressionSessionRef s = NULL;
    NSDictionary *spec = @{ (id)kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder: @YES };
    OSStatus st = VTDecompressionSessionCreate(NULL, m->fmt, (__bridge CFDictionaryRef)spec, NULL, &cb, &s);
    if (st) { fprintf(stderr, "session %d\n", (int)st); r.errs = 1 << 20; return r; }
    CFBooleanRef hw = NULL; VTSessionCopyProperty(s, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, NULL, &hw); r.hw = hw == kCFBooleanTrue;
    for (NSUInteger i = first; i <= last && i < m->samples.count; i++) {
        CMSampleBufferRef sb = (__bridge CMSampleBufferRef)m->samples[i], x = recovery && i == first ? with_recovery(sb) : NULL;
        VTDecompressionSessionDecodeFrame(s, x ? x : sb, 0, NULL, NULL); if (x) CFRelease(x);   // a refused picture also reaches the callback
    }
    VTDecompressionSessionWaitForAsynchronousFrames(s); VTDecompressionSessionInvalidate(s); CFRelease(s);
    return r;
}

static Movie gM[2]; static int gWrong[2], gErr[2], gBadSessions; static pthread_mutex_t gL = PTHREAD_MUTEX_INITIALIZER;
static void *one(void *a)
{
    const int k = (int)(intptr_t)a;
    @autoreleasepool {
        Run r = decode(&gM[k], 0, NSUIntegerMax, false); int wrong = 0;
        for (NSNumber *t in gM[k].solo) if (![gM[k].solo[t] isEqual:r.got[t]]) wrong++;
        pthread_mutex_lock(&gL); gWrong[k] += wrong; gErr[k] += r.errs; if (wrong || r.errs) gBadSessions++; pthread_mutex_unlock(&gL);
        CFRelease((__bridge CFTypeRef)r.got);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc < 4) { fprintf(stderr, "usage: xevtpair pair <a.mov> <b.mov> [rounds] | xevtpair middle <a.mov> <first> <last> [recovery]\n"); return 2; }
        if (getenv("XEVT_PLUGIN")) { NSArray *all = MTLCopyAllDevices(); if (!all.count) return 2; }
        else if (NMXVT_Register(5000)) { fprintf(stderr, "register failed\n"); return 2; }
        if (!strcmp(argv[1], "middle")) {
            if (argc < 5) return 2;
            const bool rec = argc > 5; Movie m = load(argv[2]); const int a = atoi(argv[3]), b = atoi(argv[4]);
            Run r = decode(&m, (NSUInteger)a, (NSUInteger)b, rec);
            printf("middle: hardware %s, %d samples, %d pictures, %d errors\n", r.hw ? "yes" : "no", b - a + 1, r.pics, r.errs);
            return rec ? r.pics != b - a + 1 : r.pics != 0 || r.errs != b - a + 1;
        }
        const int rounds = argc > 4 ? atoi(argv[4]) : 20; bool hw = true;
        for (int k = 0; k < 2; k++) {
            gM[k] = load(argv[2 + k]); Run r = decode(&gM[k], 0, NSUIntegerMax, false); gM[k].solo = r.got; hw = hw && r.hw;
            if (r.errs || !r.pics) { fprintf(stderr, "%s alone: %d pictures, %d errors\n", argv[2 + k], r.pics, r.errs); return 2; }
        }
        for (int i = 0; i < rounds; i++) {
            pthread_t t[2]; for (int k = 0; k < 2; k++) pthread_create(&t[k], NULL, one, (void *)(intptr_t)k);
            for (int k = 0; k < 2; k++) pthread_join(t[k], NULL);
        }
        printf("pair: hardware %s, %d sessions, %d with a wrong picture or an error (%d and %d wrong, %d and %d errors)\n",
               hw ? "yes" : "no", 2 * rounds, gBadSessions, gWrong[0], gWrong[1], gErr[0], gErr[1]);
        return gBadSessions != 0;
    }
}
