// xevtvp9test: a VP9 or AV1 .ivf through VideoToolbox with the XeGfx decoder registered (vt/xevt.c), every output picture
// checked against libvpx's / libaom's .md5 (I420 at the frame's size; 10-bit as 16-bit little-endian samples).
//   xevtvp9test <file.ivf> <file.md5> [apple]     apple: do not register ours (Apple's decoder, if any)
#include <CommonCrypto/CommonDigest.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/av1parse.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"
int32_t NMXVT_Register(int rating);

static char (*WANT)[33]; static int NWANT, SHOWN, BAD, ERRS;
static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (b && fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    fclose(f); return b;
}
static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static void out_cb(void *ref, void *fref, OSStatus st, VTDecodeInfoFlags fl, CVImageBufferRef pb, CMTime pts, CMTime dur)
{
    (void)ref; (void)fref; (void)pts; (void)dur;
    if (st) { ERRS++; return; }
    if (!pb || (fl & kVTDecodeInfo_FrameDropped)) return;
    CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    const OSType pf = CVPixelBufferGetPixelFormatType(pb);
    const bool ten = pf == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || pf == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    const size_t w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb), cw = (w + 1) / 2, ch = (h + 1) / 2, b = ten ? 2 : 1;
    const uint8_t *y = CVPixelBufferGetBaseAddressOfPlane(pb, 0), *uv = CVPixelBufferGetBaseAddressOfPlane(pb, 1);
    const size_t ys = CVPixelBufferGetBytesPerRowOfPlane(pb, 0), uvs = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    uint8_t *i420 = malloc((w * h + 2 * cw * ch) * b), *U = i420 + w * h * b, *V = U + cw * ch * b;
    for (size_t r = 0; r < h; r++) {
        if (!ten) memcpy(i420 + r * w, y + r * ys, w);
        else for (size_t c = 0; c < w; c++) ((uint16_t *)i420)[r * w + c] = ((const uint16_t *)(y + r * ys))[c] >> 6;
    }
    for (size_t r = 0; r < ch; r++) for (size_t c = 0; c < cw; c++) {
        if (!ten) { U[r * cw + c] = uv[r * uvs + 2 * c]; V[r * cw + c] = uv[r * uvs + 2 * c + 1]; }
        else { const uint16_t *s = (const uint16_t *)(uv + r * uvs); ((uint16_t *)U)[r * cw + c] = s[2 * c] >> 6; ((uint16_t *)V)[r * cw + c] = s[2 * c + 1] >> 6; }
    }
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    unsigned char dg[16]; CC_MD5(i420, (CC_LONG)((w * h + 2 * cw * ch) * b), dg); free(i420);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", dg[i]);
    if (SHOWN >= NWANT || strcmp(hex, WANT[SHOWN])) { if (++BAD <= 3) printf("frame %d (%zux%zu %s): %s, want %s\n", SHOWN + 1, w, h, ten ? "x420" : "NV12", hex, SHOWN < NWANT ? WANT[SHOWN] : "-"); }
    SHOWN++;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: xevtvp9test file.ivf file.md5 [apple]\n"); return 2; }
    const bool apple = argc > 3 && !strcmp(argv[3], "apple");
    size_t n; uint8_t *ivf = slurp(argv[1], &n);
    if (!ivf || n < 44 || memcmp(ivf, "DKIF", 4) || (memcmp(ivf + 8, "VP90", 4) && memcmp(ivf + 8, "AV01", 4))) { fprintf(stderr, "not a VP9 or AV1 .ivf\n"); return 2; }
    const bool av1 = !memcmp(ivf + 8, "AV01", 4);
    FILE *f = fopen(argv[2], "r"); char line[512];
    if (!f) { fprintf(stderr, "no %s\n", argv[2]); return 2; }
    while (fgets(line, sizeof line, f)) { WANT = realloc(WANT, sizeof *WANT * (size_t)(NWANT + 1)); memcpy(WANT[NWANT], line, 32); WANT[NWANT++][32] = 0; }
    fclose(f);
    const int W = (int)rd16(ivf + 12), H = (int)rd16(ivf + 14);
    const uint8_t b0 = ivf[32 + 12];
    const int profile = ((b0 >> 5) & 1) | ((b0 >> 4) & 1) << 1, depth = profile == 2 ? 10 : 8;
    // vpcC: version 1, flags 0, profile, level 0, bitDepth<<4 | chroma 1 (4:2:0 colocated) << 1 | video range,
    // primaries/transfer/matrix 2 (unspecified), codec init data size 0
    const uint8_t vpcc[12] = { 1, 0, 0, 0, (uint8_t)profile, 0, (uint8_t)(depth << 4 | 1 << 1), 2, 2, 2, 0, 0 };
    CFDataRef d = CFDataCreate(NULL, vpcc, sizeof vpcc);
    if (av1) {   // av1C: marker and version, then profile / level / tier / depth / chroma as in the sequence header, then that OBU
        const uint8_t *t = ivf + 44; const size_t tn = rd32(ivf + 32); Av1Seq sq; int found = 0;
        for (size_t p = 0; p < tn && !found; ) {
            Av1Obu ob; if (av1_obu(t + p, tn - p, &ob)) break;
            if (ob.type == AV1_OBU_SEQUENCE_HEADER && !av1_parse_sequence_header(&sq, t + p + ob.header_len, ob.payload_len)) {
                uint8_t *c = malloc(4 + ob.header_len + ob.payload_len);
                c[0] = 0x81; c[1] = (uint8_t)(sq.profile << 5 | (sq.seq_level_idx[0] & 31));
                c[2] = (uint8_t)((sq.bit_depth > 8) << 6 | (sq.bit_depth == 12) << 5 | sq.mono_chrome << 4 | sq.subsampling_x << 3 |
                                 sq.subsampling_y << 2 | sq.chroma_sample_position);
                c[3] = 0; memcpy(c + 4, t + p, ob.header_len + ob.payload_len);
                CFRelease(d); d = CFDataCreate(NULL, c, (CFIndex)(4 + ob.header_len + ob.payload_len)); free(c); found = 1;
            }
            p += ob.header_len + ob.payload_len;
        }
        if (!found) { fprintf(stderr, "no sequence header in the first temporal unit\n"); return 2; }
    }
    const void *ak[] = { av1 ? CFSTR("av1C") : CFSTR("vpcC") }, *av[] = { d };
    CFDictionaryRef atoms = CFDictionaryCreate(NULL, ak, av, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *ek[] = { kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms }, *ev[] = { atoms };
    CFDictionaryRef ext = CFDictionaryCreate(NULL, ek, ev, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CMVideoFormatDescriptionRef fmt = NULL;
    if (CMVideoFormatDescriptionCreate(NULL, av1 ? (CMVideoCodecType)'av01' : kCMVideoCodecType_VP9, W, H, ext, &fmt)) { fprintf(stderr, "no format description\n"); return 1; }
    VTRegisterSupplementalVideoDecoderIfAvailable(kCMVideoCodecType_VP9);   // as Safari does: VT takes vp09 only after this
    if (!apple && NMXVT_Register(5000)) { fprintf(stderr, "register failed\n"); return 1; }
    const void *sk[] = { kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder }, *sv[] = { kCFBooleanTrue };
    CFDictionaryRef spec = apple ? NULL : CFDictionaryCreate(NULL, sk, sv, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    VTDecompressionOutputCallbackRecord cb = { out_cb, NULL };
    VTDecompressionSessionRef ses = NULL;
    OSStatus st = VTDecompressionSessionCreate(NULL, fmt, spec, NULL, &cb, &ses);
    if (st) { fprintf(stderr, "VTDecompressionSessionCreate = %d\n", (int)st); return 1; }
    CFBooleanRef hw = NULL; VTSessionCopyProperty(ses, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder, NULL, &hw);
    int samples = 0;
    for (size_t o = 32; o + 12 <= n; ) {
        const size_t sz = rd32(ivf + o); o += 12;
        if (o + sz > n) break;
        CMBlockBufferRef bb = NULL; CMSampleBufferRef sb = NULL;
        CMBlockBufferCreateWithMemoryBlock(NULL, ivf + o, sz, kCFAllocatorNull, NULL, 0, sz, 0, &bb);
        const size_t ssz = sz;
        CMSampleTimingInfo ti = { CMTimeMake(1, 30), CMTimeMake(samples, 30), kCMTimeInvalid };
        CMSampleBufferCreateReady(NULL, bb, fmt, 1, 1, &ti, 1, &ssz, &sb);
        VTDecodeInfoFlags fl = 0;
        st = VTDecompressionSessionDecodeFrame(ses, sb, 0, NULL, &fl);
        if (st) ERRS++;
        CFRelease(sb); CFRelease(bb);
        o += sz; samples++;
    }
    VTDecompressionSessionWaitForAsynchronousFrames(ses);
    printf("%s: hw %s, %d samples, %d pictures, %d of %d MD5 match, %d errors\n", argv[1], hw == kCFBooleanTrue ? "yes" : "no",
           samples, SHOWN, SHOWN - BAD, NWANT, ERRS);
    VTDecompressionSessionInvalidate(ses); CFRelease(ses);
    return BAD || ERRS || SHOWN != NWANT;
}
