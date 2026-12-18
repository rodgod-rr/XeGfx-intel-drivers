// xevttest: decode an Annex B H.264 file through VideoToolbox with the XeGfx decoder registered in this process
// (vt/xevt.c, rated above Apple's), and compare each picture with reference NV12 frames (tools/h264ref.swift).
//   xevttest <in.h264> <ref.nv12> <width> <height> [apple]
// "apple" leaves our decoder out, to time Apple's own decoder on the same stream.
#include "../src/h264parse.h"
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int32_t NMXVT_Register(int rating);

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) { perror(p); exit(1); } fclose(f); return b;
}
static double psnr(const uint8_t *a, const uint8_t *b, size_t n)
{
    double se = 0; for (size_t i = 0; i < n; i++) { const int d = a[i] - b[i]; se += d * d; }
    return se == 0 ? 99.0 : 10 * log10(255.0 * 255.0 * n / se);
}
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static unsigned W, H; static size_t FSZ; static const uint8_t *REF; static int NREF;
static int got, bad, errs; static double worst = 99, sum;
static uint8_t *pic;

static void out_cb(void *ref, void *src, OSStatus st, VTDecodeInfoFlags fl, CVImageBufferRef img, CMTime pts, CMTime dur)
{
    (void)ref; (void)src; (void)fl; (void)pts; (void)dur;
    if (st || !img) { errs++; fprintf(stderr, "frame error %d\n", (int)st); return; }
    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    const uint8_t *y = CVPixelBufferGetBaseAddressOfPlane(img, 0), *uv = CVPixelBufferGetBaseAddressOfPlane(img, 1);
    const size_t ys = CVPixelBufferGetBytesPerRowOfPlane(img, 0), uvs = CVPixelBufferGetBytesPerRowOfPlane(img, 1);
    for (unsigned r = 0; r < H; r++) memcpy(pic + (size_t)r * W, y + r * ys, W);
    for (unsigned r = 0; r < H / 2; r++) memcpy(pic + (size_t)W * H + (size_t)r * W, uv + r * uvs, W);
    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    if (getenv("XEVT_TEST_NOCMP")) { got++; sum += 99; return; }
    double best = 0;
    for (int k = got - 8; k <= got + 8; k++) if (k >= 0 && k < NREF) { const double p = psnr(pic, REF + (size_t)k * FSZ, FSZ); if (p > best) best = p; }
    if (best < worst) worst = best;
    if (best < 40) bad++;
    sum += best; got++;
}

int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "usage: xevttest <in.h264> <ref.nv12> <width> <height> [apple]\n"); return 2; }
    W = (unsigned)atoi(argv[3]); H = (unsigned)atoi(argv[4]); FSZ = (size_t)W * H * 3 / 2;
    const bool apple = argc > 5 && !strcmp(argv[5], "apple");
    size_t n, rn; uint8_t *bs = slurp(argv[1], &n); REF = slurp(argv[2], &rn); NREF = (int)(rn / FSZ);
    pic = malloc(FSZ);

    // the parameter sets, then one sample per picture (a VCL NAL unit with first_mb_in_slice 0 starts one)
    const uint8_t *sps = NULL, *pps = NULL; size_t spsn = 0, ppsn = 0;
    size_t pos = 0; const uint8_t *nal; size_t len;
    while (h264_next_annexb(bs, n, &pos, &nal, &len) && !(sps && pps)) {
        if ((nal[0] & 31) == 7 && !sps) { sps = nal; spsn = len; }
        if ((nal[0] & 31) == 8 && !pps) { pps = nal; ppsn = len; }
    }
    const uint8_t *ps[2] = { sps, pps }; const size_t psn[2] = { spsn, ppsn };
    CMVideoFormatDescriptionRef fmt = NULL;
    if (CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, 2, ps, psn, 4, &fmt)) { fprintf(stderr, "no format description\n"); return 1; }
    VTDecompressionOutputCallbackRecord cb = { out_cb, NULL };
    OSType pf = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef npf = CFNumberCreate(NULL, kCFNumberSInt32Type, &pf);
    const void *ak[] = { kCVPixelBufferPixelFormatTypeKey }; const void *av[] = { npf };
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, ak, av, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    VTDecompressionSessionRef ses = NULL;
    if (getenv("XEVT_TEST_WARM")) {   // a first session that decodes one picture, then the real one a second later
        VTDecompressionSessionRef s0 = NULL;
        if (!VTDecompressionSessionCreate(NULL, fmt, NULL, attrs, &cb, &s0)) {
            size_t p0 = 0; const uint8_t *n0; size_t l0; uint8_t *a0 = malloc(n + 4); size_t an = 0;
            while (h264_next_annexb(bs, n, &p0, &n0, &l0)) if ((n0[0] & 31) == 5) { a0[0] = (uint8_t)(l0 >> 24); a0[1] = (uint8_t)(l0 >> 16); a0[2] = (uint8_t)(l0 >> 8); a0[3] = (uint8_t)l0; memcpy(a0 + 4, n0, l0); an = 4 + l0; break; }
            CMBlockBufferRef b0 = NULL; CMSampleBufferRef sb0 = NULL;
            CMBlockBufferCreateWithMemoryBlock(NULL, a0, an, kCFAllocatorNull, NULL, 0, an, 0, &b0);
            CMSampleBufferCreateReady(NULL, b0, fmt, 1, 0, NULL, 1, &an, &sb0);
            VTDecompressionSessionDecodeFrame(s0, sb0, 0, NULL, NULL); VTDecompressionSessionWaitForAsynchronousFrames(s0);
            CFBooleanRef h0 = NULL; VTSessionCopyProperty(s0, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, NULL, &h0);
            printf("warm-up session: hardware %s\n", h0 == kCFBooleanTrue ? "yes" : "no");
            VTDecompressionSessionInvalidate(s0); CFRelease(s0); CFRelease(sb0); CFRelease(b0); free(a0);
            got = 0; sum = 0; worst = 99; bad = 0; errs = 0; sleep(1);
        }
    }
    if (getenv("XEVT_TEST_LATE")) {   // a session before registering: does VideoToolbox read the decoder list again?
        VTDecompressionSessionRef s0 = NULL;
        if (!VTDecompressionSessionCreate(NULL, fmt, NULL, attrs, &cb, &s0)) { VTDecompressionSessionInvalidate(s0); CFRelease(s0); }
    }
    if (!apple && NMXVT_Register(5000)) { fprintf(stderr, "register failed\n"); return 1; }
    OSStatus st = VTDecompressionSessionCreate(NULL, fmt, NULL, attrs, &cb, &ses);
    if (st) { fprintf(stderr, "VTDecompressionSessionCreate = %d\n", (int)st); return 1; }
    CFBooleanRef hw = NULL;
    VTSessionCopyProperty(ses, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, NULL, &hw);
    printf("decoder: %s, hardware %s\n", apple ? "Apple" : "XeGfx registered", hw == kCFBooleanTrue ? "yes" : "no");

    uint8_t *au = malloc(n + 64); size_t aun = 0; int samples = 0;
    const double t0 = now_ms();
    pos = 0;
    for (bool more = true; more; ) {
        more = h264_next_annexb(bs, n, &pos, &nal, &len);
        const int t = more ? nal[0] & 31 : 0;
        const bool vcl = t == 1 || t == 5;
        if (aun && (!more || (vcl && len > 1 && (nal[1] & 0x80)))) {   // a new picture: send the one gathered so far
            CMBlockBufferRef bb = NULL; CMSampleBufferRef sb = NULL;
            CMBlockBufferCreateWithMemoryBlock(NULL, au, aun, kCFAllocatorNull, NULL, 0, aun, 0, &bb);
            CMSampleTimingInfo ti = { kCMTimeInvalid, CMTimeMake(samples, 30), kCMTimeInvalid };
            CMSampleBufferCreateReady(NULL, bb, fmt, 1, 1, &ti, 1, &aun, &sb);
            VTDecodeInfoFlags fo = 0;
            st = VTDecompressionSessionDecodeFrame(ses, sb, 0, NULL, &fo);
            if (st) { fprintf(stderr, "DecodeFrame = %d at sample %d\n", (int)st, samples); return 1; }
            CFRelease(sb); CFRelease(bb); aun = 0; samples++;
        }
        if (vcl) { au[aun] = (uint8_t)(len >> 24); au[aun + 1] = (uint8_t)(len >> 16); au[aun + 2] = (uint8_t)(len >> 8); au[aun + 3] = (uint8_t)len; memcpy(au + aun + 4, nal, len); aun += 4 + len; }
    }
    VTDecompressionSessionWaitForAsynchronousFrames(ses);
    const double ms = now_ms() - t0;
    VTDecompressionSessionInvalidate(ses);
    printf("%d samples, %d pictures (reference %d), mean PSNR %.2f dB, worst %.2f, %d below 40 dB, %d errors; %.1f ms (%.2f ms/picture)\n",
           samples, got, NREF, got ? sum / got : 0, worst, bad, errs, ms, got ? ms / got : 0);
    return got == NREF && !bad && !errs ? 0 : 1;
}
