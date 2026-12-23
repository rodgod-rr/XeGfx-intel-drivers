// xevt.c: the XeGfx H.264, HEVC, VP9 and AV1 decoders (src/xeh264dec.c, xehevcdec.c, xevp9dec.c, xeav1dec.c; Vulkan Video on the Intel video engine)
// as VideoToolbox decoders.
// The decoder object, the session start and the output are NullMoth's vendor/nvenc/vt/nvencvt_dec.c (mickys/nvenc, MIT,
// third_party/LICENSE.nvenc), cut down to H.264 with synchronous output. Apple's SPI declarations come from WebKit
// (third_party/webkit-spi, BSD).
// Loaded by the XeGfx Metal plugin's libnmxvt hook (plugin/NVMTLDevice.m, nvmtl_nmxvt_register) through NMXVT_Register.
// Environment: XEVT_LOG=1 logs to stderr; XEVT_NO_H264=1 / XEVT_NO_HEVC=1 / XEVT_NO_VP9=1 / XEVT_NO_AV1=1 leave that codec out.
#include "../src/xehost.h"
#include "../src/xeh264dec.h"
#include "../src/xehevcdec.h"
#include "../src/xeav1dec.h"
#include "../src/xevp9dec.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <os/log.h>

typedef struct CMBaseProtocolVTable CMBaseProtocolVTable;
typedef struct CMBaseProtocolTable CMBaseProtocolTable;
#include "../third_party/webkit-spi/CMBaseObjectSPI.h"

typedef CMBaseObjectRef VTVideoDecoderRef;
typedef void *VTVideoDecoderSession;
typedef void *VTVideoDecoderFrame;
extern CMBaseClassID VTVideoDecoderGetClassID(void);
extern CVPixelBufferPoolRef VTDecoderSessionGetPixelBufferPool(VTVideoDecoderSession);
extern OSStatus VTDecoderSessionSetPixelBufferAttributes(VTVideoDecoderSession, CFDictionaryRef);
extern OSStatus VTDecoderSessionEmitDecodedFrame(VTVideoDecoderSession, VTVideoDecoderFrame, OSStatus, VTDecodeInfoFlags, CVImageBufferRef);

#pragma pack(push, 4)
typedef struct {
    uint32_t version;
    OSStatus (*startSession)(VTVideoDecoderRef, VTVideoDecoderSession, CMVideoFormatDescriptionRef);
    OSStatus (*decodeFrame)(VTVideoDecoderRef, VTVideoDecoderFrame, CMSampleBufferRef, VTDecodeFrameFlags, VTDecodeInfoFlags *);
    OSStatus (*copySupportedPropertyDictionary)(VTVideoDecoderRef, CFDictionaryRef *);
    OSStatus (*setProperties)(VTVideoDecoderRef, CFDictionaryRef);
    OSStatus (*copySerializableProperties)(VTVideoDecoderRef, CFAllocatorRef, CFDictionaryRef *);
    Boolean  (*canAcceptFormatDescription)(VTVideoDecoderRef, CMFormatDescriptionRef);
    OSStatus (*finishDelayedFrames)(VTVideoDecoderRef);
    void *reserved[3];
} DecoderClass;
#pragma pack(pop)
typedef struct { CMBaseVTable base; const DecoderClass *decoderClass; } DecoderVTable;

#define DECODER_ID "org.xegfx.videodecoder.avc"
#define DECODER_ID_VP9 "org.xegfx.videodecoder.vp9"
#define DECODER_ID_HEVC "org.xegfx.videodecoder.hevc"
#define DECODER_ID_AV1 "org.xegfx.videodecoder.av1"
// LOG: every session's start, end and errors go to the unified log (subsystem org.xegfx.video), the first frames too
// with XEVT_LOG=1, which also copies everything to stderr
static bool gLog;
static os_log_t xlog(void) { static os_log_t l; static dispatch_once_t o; dispatch_once(&o, ^{ l = os_log_create("org.xegfx.video", "xevt"); }); return l; }
#define LOG(...) do { char b_[512]; snprintf(b_, sizeof b_, __VA_ARGS__); os_log(xlog(), "xevt: %{public}s", b_); \
                      if (gLog) fprintf(stderr, "xevt: %s\n", b_); } while (0)
static void xevt_err(const char *m) { LOG("decoder: %s", m); }
static double nowms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

typedef struct {
    pthread_mutex_t lock;
    VTVideoDecoderSession session;
    FourCharCode codec; OSType pf;
    XeH264Dec dec; XeVp9Dec v9; XeHevcDec *hv; XeAv1Dec *av; bool opened;
    int nalLen, w, h;
    CFDictionaryRef colour;
    unsigned frames, errors;
    double tIn, tEngine, tCopy;
    uint8_t *tmp; size_t tmpCap;
} DState;
static DState *dstate(VTVideoDecoderRef o) { return *(DState **)CMBaseObjectGetDerivedStorage(o); }
static bool is_hevc(FourCharCode c) { return c == kCMVideoCodecType_HEVC || c == 'hev1'; }
static bool is_av1(FourCharCode c) { return c == 'av01'; }

// ---- base object ----
static OSStatus b_invalidate(CMBaseObjectRef o)
{
    DState *s = dstate(o); if (!s) return noErr;
    pthread_mutex_lock(&s->lock);
    if (s->opened) {
        if (s->codec == kCMVideoCodecType_VP9) xevp9dec_close(&s->v9);
        else if (is_hevc(s->codec)) xehevcdec_close(s->hv);
        else if (is_av1(s->codec)) xeav1dec_close(s->av);
        else xeh264dec_close(&s->dec);
        s->opened = false;
    }
    if (s->colour) { CFRelease(s->colour); s->colour = NULL; }
    if (s->frames) LOG("per frame: decodeFrame %.2f ms (engine %.2f, copy %.2f); %u frames, %u errors; %u direct copies in the process",
                       s->tIn / s->frames, s->tEngine / s->frames, s->tCopy / s->frames, s->frames, s->errors, (unsigned)xehost_copies);
    pthread_mutex_unlock(&s->lock);
    return noErr;
}
static void b_finalize(CMBaseObjectRef o)
{
    DState *s = dstate(o); if (!s) return;
    b_invalidate(o); pthread_mutex_destroy(&s->lock); free(s->tmp); free(s->hv); free(s->av); free(s);
    *(DState **)CMBaseObjectGetDerivedStorage(o) = NULL;
}
static CFStringRef b_desc(CMBaseObjectRef o)
{
    DState *s = dstate(o);
    return s && s->codec == kCMVideoCodecType_VP9 ? CFSTR("XeGfx VP9 decoder (Intel video engine, Vulkan Video)")
         : s && is_hevc(s->codec) ? CFSTR("XeGfx HEVC decoder (Intel video engine, Vulkan Video)")
         : s && is_av1(s->codec) ? CFSTR("XeGfx AV1 decoder (Intel video engine, Vulkan Video)")
                                  : CFSTR("XeGfx H.264 decoder (Intel video engine, Vulkan Video)");
}
static OSStatus b_copyProperty(CMBaseObjectRef o, CFStringRef key, CFAllocatorRef al, void *out)
{
    (void)o; (void)al;
    if (CFEqual(key, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder)) { *(CFTypeRef *)out = kCFBooleanTrue; return noErr; }
    return kCMBaseObjectError_ValueNotAvailable;
}
static OSStatus b_setProperty(CMBaseObjectRef o, CFStringRef key, CFTypeRef v) { (void)o; (void)key; (void)v; return noErr; }

// ---- decoder class ----
// The output pixel buffers: NV12 (or 10-bit x420) IOSurfaces that Metal can use, else the clients' conformers copy every frame
static OSStatus set_pb_attrs(DState *s, OSType pf)
{
    CFNumberRef npf = CFNumberCreate(NULL, kCFNumberSInt32Type, &pf), nw = CFNumberCreate(NULL, kCFNumberIntType, &s->w), nh = CFNumberCreate(NULL, kCFNumberIntType, &s->h);
    CFDictionaryRef ios = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *k[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey, kCVPixelBufferIOSurfacePropertiesKey, kCVPixelBufferMetalCompatibilityKey };
    const void *v[] = { npf, nw, nh, ios, kCFBooleanTrue };
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, k, v, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const OSStatus st = VTDecoderSessionSetPixelBufferAttributes(s->session, attrs);
    CFRelease(attrs); CFRelease(ios); CFRelease(npf); CFRelease(nw); CFRelease(nh);
    return st;
}
static void keep_colour(DState *s, CMVideoFormatDescriptionRef fmt)
{
    CFMutableDictionaryRef col = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const CFStringRef ck[] = { kCMFormatDescriptionExtension_ColorPrimaries, kCMFormatDescriptionExtension_TransferFunction, kCMFormatDescriptionExtension_YCbCrMatrix };
    for (int i = 0; i < 3; i++) { CFTypeRef x = CMFormatDescriptionGetExtension(fmt, ck[i]); if (x) CFDictionarySetValue(col, ck[i], x); }
    // HDR10 metadata, as Apple's decoders attach it
    CFTypeRef md = CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_MasteringDisplayColorVolume);
    if (md) CFDictionarySetValue(col, kCVImageBufferMasteringDisplayColorVolumeKey, md);
    CFTypeRef cl = CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_ContentLightLevelInfo);
    if (cl) CFDictionarySetValue(col, kCVImageBufferContentLightLevelInfoKey, cl);
    if (s->colour) CFRelease(s->colour);
    s->colour = col;
}

// VP9: profile, bit depth and range from the vpcC box (ISO VP codec configuration: version, flags, profile, level,
// bitDepth:4 chromaSubsampling:3 videoFullRangeFlag:1, ...); without one, 8-bit 4:2:0 video range
static OSStatus v9_startSession(DState *s, VTVideoDecoderSession session, CMVideoFormatDescriptionRef fmt)
{
    pthread_mutex_lock(&s->lock);
    s->session = session;
    const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fmt);
    int profile = 0, depth = 8, chroma = 1; bool full = false;
    CFDictionaryRef atoms = CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
    CFDataRef vpcc = atoms && CFGetTypeID(atoms) == CFDictionaryGetTypeID() ? CFDictionaryGetValue(atoms, CFSTR("vpcC")) : NULL;
    if (vpcc && CFGetTypeID(vpcc) == CFDataGetTypeID() && CFDataGetLength(vpcc) >= 7) {
        const uint8_t *b = CFDataGetBytePtr(vpcc);
        profile = b[4]; depth = b[6] >> 4; chroma = (b[6] >> 1) & 7; full = b[6] & 1;
    } else {
        CFTypeRef fr = CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_FullRangeVideo);
        full = fr && CFEqual(fr, kCFBooleanTrue);
    }
    s->w = dim.width; s->h = dim.height;
    // 4:2:0 (vpcC chroma 0 or 1), profile 0 at 8 bits or profile 2 at 10 bits, up to 4096x4096
    const bool ok = chroma <= 1 && ((profile == 0 && depth == 8) || (profile == 2 && depth == 10)) &&
                    s->w > 0 && s->h > 0 && s->w <= 4096 && s->h <= 4096;
    LOG("startSession: VP9 %dx%d profile %d, %d-bit, %s range%s%s", s->w, s->h, profile, depth, full ? "full" : "video",
        vpcc ? "" : " (no vpcC)", ok ? "" : " - NOT SUPPORTED");
    if (!ok) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderUnsupportedDataFormatErr; }
    if (xevp9dec_open(&s->v9, profile, (unsigned)s->w, (unsigned)s->h)) {
        LOG("startSession: Vulkan Video session failed"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr;
    }
    s->opened = true;
    const OSType pf = depth == 10 ? (full ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange : kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)
                                  : (full ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    s->pf = pf;
    const OSStatus st = set_pb_attrs(s, pf);
    keep_colour(s, fmt);
    LOG("startSession: pixel buffer attributes -> %d", (int)st);
    pthread_mutex_unlock(&s->lock);
    return noErr;
}

// one VP9 sample: a frame or a superframe (hidden frames and the one shown); the last picture shown is emitted
static OSStatus v9_decodeFrame(DState *s, VTVideoDecoderFrame frame, const uint8_t *p, size_t len, CVPixelBufferRef *pbOut, int *gotOut)
{
    OSStatus res = noErr; int got = 0;
    const int r = xevp9dec_sample(&s->v9, p, len);
    if (r < 0) res = kVTVideoDecoderBadDataErr;
    s->tEngine += s->v9.engine_ms;
    int gw = 0, gh = 0;
    while (xevp9dec_pop(&s->v9)) { if (got) xevp9dec_release(&s->v9, got - 1); got = s->v9.cur_surf + 1; gw = s->v9.cur_w; gh = s->v9.cur_h; }
    if (!res && got) {
        CVPixelBufferRef pb = NULL;
        CVPixelBufferPoolRef pool = VTDecoderSessionGetPixelBufferPool(s->session);
        if (gw != s->w || gh != s->h) {
            // a frame of another size (VP9 reference scaling): a buffer of its own size, as Apple's decoders emit
            CFDictionaryRef ios = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            const void *k[] = { kCVPixelBufferIOSurfacePropertiesKey, kCVPixelBufferMetalCompatibilityKey }, *v[] = { ios, kCFBooleanTrue };
            CFDictionaryRef a = CFDictionaryCreate(NULL, k, v, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            if (CVPixelBufferCreate(NULL, (size_t)gw, (size_t)gh, s->pf, a, &pb)) pb = NULL;
            CFRelease(a); CFRelease(ios);
            if (!pb) res = kVTVideoDecoderMalfunctionErr;
        } else if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &pb) || !pb) res = kVTVideoDecoderMalfunctionErr;
        if (pb) {
            const double tc = nowms();
            CVPixelBufferLockBaseAddress(pb, 0); xehost_surface = CVPixelBufferGetIOSurface(pb);
            const unsigned w = (unsigned)CVPixelBufferGetWidth(pb), h = (unsigned)CVPixelBufferGetHeight(pb);
            if (xevp9dec_read(&s->v9, got - 1, CVPixelBufferGetBaseAddressOfPlane(pb, 0), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
                              CVPixelBufferGetBaseAddressOfPlane(pb, 1), CVPixelBufferGetBytesPerRowOfPlane(pb, 1),
                              w < (unsigned)gw ? w : (unsigned)gw, h < (unsigned)gh ? h : (unsigned)gh))
                res = kVTVideoDecoderMalfunctionErr;
            xehost_surface = NULL; CVPixelBufferUnlockBaseAddress(pb, 0);
            if (s->colour) CVBufferSetAttachments(pb, s->colour, kCVAttachmentMode_ShouldPropagate);
            s->tCopy += nowms() - tc;
        }
        *pbOut = pb;
    }
    if (got) xevp9dec_release(&s->v9, got - 1);
    (void)frame;
    *gotOut = got;
    return res;
}

// HEVC: Main (and Main Still Picture) at 8 bits, Main 10 at 10 bits, 4:2:0, up to 4096x4096; the parameter sets of the
// hvcC box go to the decoder first (hev1 may also carry them in its samples)
static OSStatus hv_startSession(DState *s, VTVideoDecoderSession session, CMVideoFormatDescriptionRef fmt)
{
    pthread_mutex_lock(&s->lock);
    s->session = session;
    size_t count = 0; int nalLen = 4;
    OSStatus st = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, NULL, NULL, &count, &nalLen);
    if (st || !count) { LOG("startSession: no HEVC parameter sets (%d)", (int)st); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderBadDataErr; }
    s->nalLen = nalLen;
    HevcParams *pp = calloc(1, sizeof *pp); int sps = -1;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *ps; size_t n;
        if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &ps, &n, NULL, NULL) || n < 2) continue;
        if (((ps[0] >> 1) & 63) == HEVC_NAL_SPS && sps < 0) sps = hevc_parse_sps(pp, ps, n);
    }
    if (sps < 0) { free(pp); LOG("startSession: no HEVC SPS"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderBadDataErr; }
    const HevcSps *sp = &pp->sps[sps];
    const int prof = sp->general_profile_idc, depth = sp->bit_depth_luma;
    const bool ok = sp->chroma_format_idc == 1 && !sp->separate_colour_plane_flag && sp->bit_depth_chroma == depth &&
                    (((prof == 1 || prof == 3) && depth == 8) || (prof == 2 && (depth == 8 || depth == 10))) &&
                    sp->width <= 4096 && sp->height <= 4096;
    const unsigned W = (unsigned)sp->width, H = (unsigned)sp->height;
    s->w = sp->width - sp->conf_win_left - sp->conf_win_right; s->h = sp->height - sp->conf_win_top - sp->conf_win_bottom;
    const bool full = sp->vui_present && sp->video_full_range_flag;
    LOG("startSession: HEVC %dx%d (coded %ux%u) profile %d, %d-bit, chroma %d, %s range%s", s->w, s->h, W, H, prof, depth,
        sp->chroma_format_idc, full ? "full" : "video", ok ? "" : " - NOT SUPPORTED");
    free(pp);
    if (!ok) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderUnsupportedDataFormatErr; }
    if (!s->hv && !(s->hv = calloc(1, sizeof *s->hv))) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr; }
    if (xehevcdec_open(s->hv, depth, W, H)) { LOG("startSession: Vulkan Video session failed"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr; }
    s->opened = true;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *ps; size_t n;
        if (!CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &ps, &n, NULL, NULL) && n) xehevcdec_nal(s->hv, ps, n);
    }
    const OSType pf = depth == 10 ? (full ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange : kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)
                                  : (full ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    s->pf = pf;
    st = set_pb_attrs(s, pf);
    keep_colour(s, fmt);
    LOG("startSession: pixel buffer attributes -> %d", (int)st);
    pthread_mutex_unlock(&s->lock);
    return noErr;
}

static bool next_lenpfx(const uint8_t *p, size_t len, int nl, size_t *pos, const uint8_t **nal, size_t *n);
// one HEVC sample: an access unit; the newest picture it completes is emitted
static OSStatus hv_decodeFrame(DState *s, const uint8_t *p, size_t len, CVPixelBufferRef *pbOut, int *gotOut)
{
    OSStatus res = noErr; int got = 0, r = 0;
    XeHevcDec *d = s->hv;
    size_t pos = 0; const uint8_t *nal; size_t n;
    while (r >= 0 && next_lenpfx(p, len, s->nalLen, &pos, &nal, &n)) { const int q = xehevcdec_nal(d, nal, n); if (q < 0) r = q; }
    if (r >= 0) { const int q = xehevcdec_flush(d); if (q < 0) r = q; }
    if (r < 0) res = kVTVideoDecoderBadDataErr;
    s->tEngine += d->engine_ms;
    int gw = 0, gh = 0;
    while (xehevcdec_pop(d)) { if (got) xehevcdec_release(d, got - 1); got = d->cur_surf + 1; gw = d->cur_w; gh = d->cur_h; }
    if (!res && got) {
        CVPixelBufferRef pb = NULL;
        CVPixelBufferPoolRef pool = VTDecoderSessionGetPixelBufferPool(s->session);
        if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &pb) || !pb) res = kVTVideoDecoderMalfunctionErr;
        else {
            const double tc = nowms();
            CVPixelBufferLockBaseAddress(pb, 0); xehost_surface = CVPixelBufferGetIOSurface(pb);
            const unsigned w = (unsigned)CVPixelBufferGetWidth(pb), h = (unsigned)CVPixelBufferGetHeight(pb);
            if (xehevcdec_read(d, got - 1, CVPixelBufferGetBaseAddressOfPlane(pb, 0), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
                               CVPixelBufferGetBaseAddressOfPlane(pb, 1), CVPixelBufferGetBytesPerRowOfPlane(pb, 1),
                               w < (unsigned)gw ? w : (unsigned)gw, h < (unsigned)gh ? h : (unsigned)gh))
                res = kVTVideoDecoderMalfunctionErr;
            xehost_surface = NULL; CVPixelBufferUnlockBaseAddress(pb, 0);
            if (s->colour) CVBufferSetAttachments(pb, s->colour, kCVAttachmentMode_ShouldPropagate);
            s->tCopy += nowms() - tc;
        }
        *pbOut = pb;
    }
    if (got) xehevcdec_release(d, got - 1);
    *gotOut = got;
    return res;
}

// AV1: Main profile (4:2:0, 8 and 10 bits), up to 4096x4096 (ANV's limit on gen12). The av1C box: four bytes, then the
// configuration OBUs (the sequence header), which go to the decoder first; a sample is a temporal unit
static OSStatus av_startSession(DState *s, VTVideoDecoderSession session, CMVideoFormatDescriptionRef fmt)
{
    pthread_mutex_lock(&s->lock);
    s->session = session;
    CFDictionaryRef atoms = CMFormatDescriptionGetExtension(fmt, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
    CFDataRef c = atoms && CFGetTypeID(atoms) == CFDictionaryGetTypeID() ? CFDictionaryGetValue(atoms, CFSTR("av1C")) : NULL;
    if (!c || CFGetTypeID(c) != CFDataGetTypeID() || CFDataGetLength(c) < 4) {
        LOG("startSession: no av1C"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderBadDataErr;
    }
    const uint8_t *a = CFDataGetBytePtr(c); const size_t an = (size_t)CFDataGetLength(c);
    Av1Seq sq; bool have = false;
    for (size_t p = 4; p < an && !have; ) {
        Av1Obu ob; if (av1_obu(a + p, an - p, &ob)) break;
        if (ob.type == AV1_OBU_SEQUENCE_HEADER && !av1_parse_sequence_header(&sq, a + p + ob.header_len, ob.payload_len)) have = true;
        p += ob.header_len + ob.payload_len;
    }
    const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(fmt);
    // without a sequence header in av1C: the profile and depth from its first bytes, the size from the description
    const int prof = have ? sq.profile : a[1] >> 5, depth = have ? sq.bit_depth : (a[2] & 0x40) ? ((a[2] & 0x20) ? 12 : 10) : 8;
    const bool mono = have ? sq.mono_chrome : (a[2] >> 4) & 1, sub = have ? sq.subsampling_x && sq.subsampling_y : (a[2] & 0x0c) == 0x0c;
    unsigned W = have ? (unsigned)sq.max_frame_width_minus_1 + 1 : (unsigned)dim.width, H = have ? (unsigned)sq.max_frame_height_minus_1 + 1 : (unsigned)dim.height;
    if (W < (unsigned)dim.width) W = (unsigned)dim.width;
    if (H < (unsigned)dim.height) H = (unsigned)dim.height;
    const bool ok = prof == 0 && !mono && sub && (depth == 8 || depth == 10) && W <= 4096 && H <= 4096;
    const bool full = have && sq.color_range;
    s->w = dim.width; s->h = dim.height;
    LOG("startSession: AV1 %dx%d (largest %ux%u) profile %d, %d-bit, %s range%s%s", s->w, s->h, W, H, prof, depth,
        full ? "full" : "video", have ? "" : " (no sequence header in av1C)", ok ? "" : " - NOT SUPPORTED");
    if (!ok) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderUnsupportedDataFormatErr; }
    if (!s->av && !(s->av = calloc(1, sizeof *s->av))) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr; }
    if (xeav1dec_open(s->av, depth, W < 64 ? 64 : W, H < 64 ? 64 : H)) {
        LOG("startSession: Vulkan Video session failed"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr;
    }
    s->opened = true;
    if (an > 4 && xeav1dec_tu(s->av, a + 4, an - 4) < 0) LOG("startSession: av1C configuration OBUs rejected");
    const OSType pf = depth == 10 ? (full ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange : kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)
                                  : (full ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    s->pf = pf;
    const OSStatus st = set_pb_attrs(s, pf);
    keep_colour(s, fmt);
    LOG("startSession: pixel buffer attributes -> %d", (int)st);
    pthread_mutex_unlock(&s->lock);
    return noErr;
}

// one AV1 sample: a temporal unit; the newest frame it shows is emitted
static OSStatus av_decodeFrame(DState *s, const uint8_t *p, size_t len, CVPixelBufferRef *pbOut, int *gotOut)
{
    OSStatus res = noErr; int got = 0;
    XeAv1Dec *d = s->av;
    if (xeav1dec_tu(d, p, len) < 0) res = kVTVideoDecoderBadDataErr;
    s->tEngine += d->engine_ms;
    int gw = 0, gh = 0;
    while (xeav1dec_pop(d)) { if (got) xeav1dec_release(d, got - 1); got = d->cur_surf + 1; gw = d->cur_w; gh = d->cur_h; }
    if (!res && got) {
        CVPixelBufferRef pb = NULL;
        CVPixelBufferPoolRef pool = VTDecoderSessionGetPixelBufferPool(s->session);
        if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &pb) || !pb) res = kVTVideoDecoderMalfunctionErr;
        else {
            const double tc = nowms();
            CVPixelBufferLockBaseAddress(pb, 0); xehost_surface = CVPixelBufferGetIOSurface(pb);
            const unsigned w = (unsigned)CVPixelBufferGetWidth(pb), h = (unsigned)CVPixelBufferGetHeight(pb);
            if (xeav1dec_read(d, got - 1, CVPixelBufferGetBaseAddressOfPlane(pb, 0), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
                              CVPixelBufferGetBaseAddressOfPlane(pb, 1), CVPixelBufferGetBytesPerRowOfPlane(pb, 1),
                              w < (unsigned)gw ? w : (unsigned)gw, h < (unsigned)gh ? h : (unsigned)gh))
                res = kVTVideoDecoderMalfunctionErr;
            xehost_surface = NULL; CVPixelBufferUnlockBaseAddress(pb, 0);
            if (s->colour) CVBufferSetAttachments(pb, s->colour, kCVAttachmentMode_ShouldPropagate);
            s->tCopy += nowms() - tc;
        }
        *pbOut = pb;
    }
    if (got) xeav1dec_release(d, got - 1);
    *gotOut = got;
    return res;
}

static OSStatus d_startSession(VTVideoDecoderRef o, VTVideoDecoderSession session, CMVideoFormatDescriptionRef fmt)
{
    DState *s = dstate(o);
    if (s->codec == kCMVideoCodecType_VP9) return v9_startSession(s, session, fmt);
    if (is_hevc(s->codec)) return hv_startSession(s, session, fmt);
    if (is_av1(s->codec)) return av_startSession(s, session, fmt);
    pthread_mutex_lock(&s->lock);
    s->session = session;
    size_t count = 0; int nalLen = 4;
    OSStatus st = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, NULL, NULL, &count, &nalLen);
    if (st || !count) { LOG("startSession: no H.264 parameter sets (%d)", (int)st); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderBadDataErr; }
    s->nalLen = nalLen;
    // what the engine decodes here: 8-bit 4:2:0, progressive (no field pictures yet), up to 4096x4096
    H264Params *pp = calloc(1, sizeof *pp); int sps = -1;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *ps; size_t n;
        if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &ps, &n, NULL, NULL) || !n) continue;
        if ((ps[0] & 31) == H264_NAL_SPS && !h264_parse_sps(pp, ps, n)) for (int k = 0; k < 32; k++) if (pp->sps[k].valid) { sps = k; break; }
    }
    if (sps < 0) { free(pp); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderBadDataErr; }
    const H264Sps *sp = &pp->sps[sps];
    const unsigned W = (unsigned)(sp->pic_width_in_mbs_minus1 + 1) * 16, H = (unsigned)(sp->pic_height_in_map_units_minus1 + 1) * 16 * (2u - (unsigned)sp->frame_mbs_only_flag);
    const bool ok = sp->chroma_format_idc == 1 && sp->bit_depth_luma_minus8 == 0 && sp->bit_depth_chroma_minus8 == 0 &&
                    sp->frame_mbs_only_flag && W <= 4096 && H <= 4096;
    s->w = sp->width; s->h = sp->height;
    const bool full = sp->video_full_range_flag;
    LOG("startSession: %dx%d (coded %ux%u) profile %d %s", s->w, s->h, W, H, sp->profile_idc, ok ? "" : "- NOT SUPPORTED");
    free(pp);
    if (!ok) { pthread_mutex_unlock(&s->lock); return kVTVideoDecoderUnsupportedDataFormatErr; }
    if (xeh264dec_open(&s->dec, W, H)) { LOG("startSession: Vulkan Video session failed"); pthread_mutex_unlock(&s->lock); return kVTVideoDecoderMalfunctionErr; }
    s->opened = true;
    for (size_t i = 0; i < count; i++) {
        const uint8_t *ps; size_t n;
        if (!CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &ps, &n, NULL, NULL) && n) xeh264dec_nal(&s->dec, ps, n);
    }
    // NV12 in IOSurfaces that Metal can use (else the clients' conformers copy every frame)
    OSType pf = full ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef npf = CFNumberCreate(NULL, kCFNumberSInt32Type, &pf), nw = CFNumberCreate(NULL, kCFNumberIntType, &s->w), nh = CFNumberCreate(NULL, kCFNumberIntType, &s->h);
    CFDictionaryRef ios = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *k[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey, kCVPixelBufferIOSurfacePropertiesKey, kCVPixelBufferMetalCompatibilityKey };
    const void *v[] = { npf, nw, nh, ios, kCFBooleanTrue };
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, k, v, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    st = VTDecoderSessionSetPixelBufferAttributes(session, attrs);
    CFRelease(attrs); CFRelease(ios); CFRelease(npf); CFRelease(nw); CFRelease(nh);
    // colour description from the format description, attached to every picture as Apple's decoders do
    CFMutableDictionaryRef col = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const CFStringRef ck[] = { kCMFormatDescriptionExtension_ColorPrimaries, kCMFormatDescriptionExtension_TransferFunction, kCMFormatDescriptionExtension_YCbCrMatrix };
    for (int i = 0; i < 3; i++) { CFTypeRef x = CMFormatDescriptionGetExtension(fmt, ck[i]); if (x) CFDictionarySetValue(col, ck[i], x); }
    s->colour = col;
    LOG("startSession: pixel buffer attributes -> %d (%s range)", (int)st, full ? "full" : "video");
    pthread_mutex_unlock(&s->lock);
    return noErr;
}

// the next NAL unit of a sample with nalLen-byte big-endian lengths
static bool next_lenpfx(const uint8_t *p, size_t len, int nl, size_t *pos, const uint8_t **nal, size_t *n)
{
    if (*pos + (size_t)nl > len) return false;
    size_t l = 0; for (int i = 0; i < nl; i++) l = (l << 8) | p[*pos + (size_t)i];
    *pos += (size_t)nl;
    if (!l || *pos + l > len) return false;
    *nal = p + *pos; *n = l; *pos += l;
    return true;
}

static OSStatus d_decodeFrame(VTVideoDecoderRef o, VTVideoDecoderFrame frame, CMSampleBufferRef sb, VTDecodeFrameFlags flags, VTDecodeInfoFlags *info)
{
    (void)flags;
    DState *s = dstate(o);
    if (info) *info = 0;
    const double tA = nowms();
    pthread_mutex_lock(&s->lock);
    OSStatus res = noErr; CVPixelBufferRef pb = NULL;
    CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sb);
    size_t len = bb ? CMBlockBufferGetDataLength(bb) : 0, avail = 0; char *p = NULL;
    if (!len || !s->opened) res = kVTVideoDecoderBadDataErr;
    else if (CMBlockBufferGetDataPointer(bb, 0, &avail, NULL, &p) || avail < len) {
        if (s->tmpCap < len) { free(s->tmp); s->tmp = malloc(len); s->tmpCap = s->tmp ? len : 0; }
        if (!s->tmp || CMBlockBufferCopyDataBytes(bb, 0, len, s->tmp)) res = kVTVideoDecoderBadDataErr; else p = (char *)s->tmp;
    }
    int r = 0, got = 0;
    if (!res && (s->codec == kCMVideoCodecType_VP9 || is_hevc(s->codec) || is_av1(s->codec))) {
        if (s->codec == kCMVideoCodecType_VP9) res = v9_decodeFrame(s, frame, (const uint8_t *)p, len, &pb, &got);
        else if (is_av1(s->codec)) res = av_decodeFrame(s, (const uint8_t *)p, len, &pb, &got);
        else res = hv_decodeFrame(s, (const uint8_t *)p, len, &pb, &got);
        if (got) s->frames++;
        if (!res && got) VTDecoderSessionEmitDecodedFrame(s->session, frame, res, 0, pb);
        else VTDecoderSessionEmitDecodedFrame(s->session, frame, res, !res ? kVTDecodeInfo_FrameDropped : 0, NULL);
        if (pb) CVPixelBufferRelease(pb);
        if (res) s->errors++;
        if ((gLog && s->frames <= 3) || res) LOG("decodeFrame %p: %s %zu bytes -> %d, picture %d, engine %.2f ms", frame,
                                                 s->codec == kCMVideoCodecType_VP9 ? "VP9" : is_av1(s->codec) ? "AV1" : "HEVC", len, (int)res,
                                                 got - 1, s->codec == kCMVideoCodecType_VP9 ? s->v9.engine_ms
                                                          : is_av1(s->codec) ? s->av->engine_ms : s->hv->engine_ms);
        s->tIn += nowms() - tA;
        pthread_mutex_unlock(&s->lock);
        return res;
    }
    if (!res) {
        size_t pos = 0; const uint8_t *nal; size_t n;
        while (r >= 0 && next_lenpfx((const uint8_t *)p, len, s->nalLen, &pos, &nal, &n)) { int q = xeh264dec_nal(&s->dec, nal, n); if (q < 0) r = q; }
        if (r >= 0) { int q = xeh264dec_flush(&s->dec); if (q < 0) r = q; }   // one sample is one access unit
        if (r < 0) res = kVTVideoDecoderBadDataErr;
        s->tEngine += s->dec.engine_ms;
        // completed pictures: normally one; only the newest is emitted
        while (xeh264dec_pop(&s->dec)) { if (got) xeh264dec_release(&s->dec, got - 1); got = s->dec.cur_surf + 1; }
    }
    if (!res && got) {
        const int surf = got - 1;
        CVPixelBufferPoolRef pool = VTDecoderSessionGetPixelBufferPool(s->session);
        if (!pool || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &pb) || !pb) res = kVTVideoDecoderMalfunctionErr;
        else {
            const double tc = nowms();
            CVPixelBufferLockBaseAddress(pb, 0); xehost_surface = CVPixelBufferGetIOSurface(pb);
            const unsigned w = (unsigned)CVPixelBufferGetWidth(pb), h = (unsigned)CVPixelBufferGetHeight(pb);
            if (xeh264dec_read_nv12(&s->dec, surf, CVPixelBufferGetBaseAddressOfPlane(pb, 0), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
                                    CVPixelBufferGetBaseAddressOfPlane(pb, 1), CVPixelBufferGetBytesPerRowOfPlane(pb, 1),
                                    w < (unsigned)s->dec.cur_w ? w : (unsigned)s->dec.cur_w, h < (unsigned)s->dec.cur_h ? h : (unsigned)s->dec.cur_h))
                res = kVTVideoDecoderMalfunctionErr;
            xehost_surface = NULL; CVPixelBufferUnlockBaseAddress(pb, 0);
            if (s->colour) CVBufferSetAttachments(pb, s->colour, kCVAttachmentMode_ShouldPropagate);
            s->tCopy += nowms() - tc;
        }
        xeh264dec_release(&s->dec, surf);
        s->frames++;
        VTDecoderSessionEmitDecodedFrame(s->session, frame, res, 0, res ? NULL : pb);
    } else VTDecoderSessionEmitDecodedFrame(s->session, frame, res, !res ? kVTDecodeInfo_FrameDropped : 0, NULL);
    if (pb) CVPixelBufferRelease(pb);
    if (res) s->errors++;
    if ((gLog && s->frames <= 3) || res) LOG("decodeFrame %p: %zu bytes -> %d, picture %d, engine %.2f ms", frame, len, (int)res, got - 1, s->dec.engine_ms);
    s->tIn += nowms() - tA;
    pthread_mutex_unlock(&s->lock);
    return res;
}

static OSStatus d_copySupported(VTVideoDecoderRef o, CFDictionaryRef *out)
{
    (void)o;
    // VideoToolbox forwards a property query to the decoder only for keys listed here
    const void *pk[] = { kVTPropertyTypeKey, kVTPropertyReadWriteStatusKey };
    const void *pv[] = { kVTPropertyType_Boolean, kVTPropertyReadWriteStatus_ReadOnly };
    CFDictionaryRef ro = CFDictionaryCreate(NULL, pk, pv, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *k[] = { kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder };
    const void *v[] = { ro };
    *out = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(ro);
    return noErr;
}
static OSStatus d_setProperties(VTVideoDecoderRef o, CFDictionaryRef d) { (void)o; (void)d; return noErr; }
static OSStatus d_copySerializable(VTVideoDecoderRef o, CFAllocatorRef al, CFDictionaryRef *out)
{
    (void)o; (void)al;
    if (out) *out = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    return noErr;
}
static Boolean d_canAccept(VTVideoDecoderRef o, CMFormatDescriptionRef f) { (void)o; (void)f; return false; }
static OSStatus d_finishDelayed(VTVideoDecoderRef o) { (void)o; return noErr; }   // output is synchronous

// CMBaseClass is packed to 4 bytes, so its function pointers sit at offsets 12 + 8n: held 4 bytes into an 8-byte-aligned
// wrapper they fall on 8-byte boundaries, which lets the linker bind them with chained fixups (as in nvencvt_dec.c)
static struct { uint32_t pad; CMBaseClass c; } __attribute__((aligned(8))) gDBaseHeld = { 0, { .version = 1, .derivedStorageSize = sizeof(void *),
    .invalidate = b_invalidate, .finalize = b_finalize, .copyDebugDescription = b_desc, .copyProperty = b_copyProperty, .setProperty = b_setProperty } };
static const struct { uint32_t pad; DecoderClass c; } __attribute__((aligned(8))) gDecHeld = { 0, { .version = 1, .startSession = d_startSession,
    .decodeFrame = d_decodeFrame, .copySupportedPropertyDictionary = d_copySupported, .setProperties = d_setProperties,
    .copySerializableProperties = d_copySerializable, .canAcceptFormatDescription = d_canAccept, .finishDelayedFrames = d_finishDelayed } };
static const DecoderVTable gDVT = { .base = { NULL, &gDBaseHeld.c }, .decoderClass = &gDecHeld.c };

static OSStatus create_instance(FourCharCode codec, CFAllocatorRef al, VTVideoDecoderRef *out)
{
    if (codec != kCMVideoCodecType_H264 && codec != kCMVideoCodecType_VP9 && !is_hevc(codec) && !is_av1(codec)) return kVTCouldNotFindVideoDecoderErr;
    CMBaseObjectRef obj = NULL;
    OSStatus st = CMDerivedObjectCreate(al, &gDVT.base, VTVideoDecoderGetClassID(), &obj);
    if (st) return st;
    DState *s = calloc(1, sizeof *s);
    pthread_mutex_init(&s->lock, NULL);
    s->codec = codec;
    *(DState **)CMBaseObjectGetDerivedStorage(obj) = s;
    *out = obj;
    LOG("instance %p", obj);
    return noErr;
}

// The registry ID of the Metal device of the Intel GPU (its accelerator's), 0 when it cannot be read
static uint64_t gpu_registry_id(void)
{
    uint64_t id = 0;
    io_iterator_t it = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching("NMXAccel"), &it) != KERN_SUCCESS) return 0;
    for (io_object_t o; (o = IOIteratorNext(it)); IOObjectRelease(o)) {
        CFTypeRef v = id ? NULL : IORegistryEntrySearchCFProperty(o, kIOServicePlane, CFSTR("vendor-id"), NULL, kIORegistryIterateRecursively | kIORegistryIterateParents);
        uint16_t vendor = 0;
        if (v && CFGetTypeID(v) == CFDataGetTypeID() && CFDataGetLength(v) >= 2) CFDataGetBytes(v, CFRangeMake(0, 2), (UInt8 *)&vendor);
        if (vendor == 0x8086) IORegistryEntryGetRegistryEntryID(o, &id);
        if (v) CFRelease(v);
    }
    IOObjectRelease(it);
    return id;
}

// Registers the decoders with VideoToolbox, rated `rating` (Apple's software decoders are rated lower).
__attribute__((visibility("default"))) int32_t NMXVT_Register(int rating)
{
    gLog = getenv("XEVT_LOG") != NULL;
    xeh264dec_log = xevt_err; xevp9dec_log = xevt_err; xehevcdec_log = xevt_err; xeav1dec_log = xevt_err;
    typedef OSStatus (*RegFn)(FourCharCode, CFDictionaryRef, void *);
    RegFn reg = (RegFn)dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoderWithInfo");
    if (!reg) { LOG("VTRegisterVideoDecoderWithInfo not found"); return kVTCouldNotFindVideoDecoderErr; }
    CFNumberRef nr = CFNumberCreate(NULL, kCFNumberIntType, &rating);
    const void *k[] = { CFSTR("CMClassImplementationID"), CFSTR("CMClassImplementationName"), CFSTR("VTRating"), CFSTR("VTIsHardwareAccelerated") };
    const struct { FourCharCode c; CFStringRef id, name; const char *idc, *off; } codecs[] = {
        { kCMVideoCodecType_H264, CFSTR(DECODER_ID), CFSTR("XeGfx - H.264 - Intel video engine"), DECODER_ID, "XEVT_NO_H264" },
        { kCMVideoCodecType_VP9, CFSTR(DECODER_ID_VP9), CFSTR("XeGfx - VP9 - Intel video engine"), DECODER_ID_VP9, "XEVT_NO_VP9" },
        { kCMVideoCodecType_HEVC, CFSTR(DECODER_ID_HEVC), CFSTR("XeGfx - HEVC - Intel video engine"), DECODER_ID_HEVC, "XEVT_NO_HEVC" },
        { 'hev1', CFSTR(DECODER_ID_HEVC), CFSTR("XeGfx - HEVC - Intel video engine"), DECODER_ID_HEVC, "XEVT_NO_HEVC" },
        { 'av01', CFSTR(DECODER_ID_AV1), CFSTR("XeGfx - AV1 - Intel video engine"), DECODER_ID_AV1, "XEVT_NO_AV1" } };
    // VideoToolbox takes vp09 (and VTIsHardwareDecodeSupported(vp09) answers yes) only once this was called in the process;
    // it also registers Apple's software VP9 decoder, rated below ours
    if (!getenv("XEVT_NO_VP9")) VTRegisterSupplementalVideoDecoderIfAvailable(kCMVideoCodecType_VP9);
    OSStatus first = kVTCouldNotFindVideoDecoderErr;
    const uint64_t gpu = gpu_registry_id();
    for (size_t i = 0; i < sizeof codecs / sizeof codecs[0]; i++) {
        if (getenv(codecs[i].off)) continue;
        const void *v[] = { codecs[i].id, codecs[i].name, nr, kCFBooleanTrue };
        CFDictionaryRef info = CFDictionaryCreate(NULL, k, v, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        const OSStatus st = reg(codecs[i].c, info, (void *)create_instance);
        if (gpu) {
            // for a client that asks for this GPU (PreferredDecoderGPURegistryID), who gets it whatever its rating. An entry of its
            // own, below everything: VideoToolbox puts a decoder that carries a GPU after those that carry none (measured on macOS 26)
            const int asked = -100;
            CFNumberRef na = CFNumberCreate(NULL, kCFNumberIntType, &asked), g = CFNumberCreate(NULL, kCFNumberSInt64Type, &gpu);
            CFStringRef id = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@.gpu"), codecs[i].id);
            CFMutableDictionaryRef own = CFDictionaryCreateMutableCopy(NULL, 0, info);
            CFDictionarySetValue(own, CFSTR("CMClassImplementationID"), id);
            CFDictionarySetValue(own, CFSTR("VTDecoderMetalRegistryID"), g); CFDictionarySetValue(own, CFSTR("VTRating"), na);
            reg(codecs[i].c, own, (void *)create_instance);
            CFRelease(own); CFRelease(id); CFRelease(g); CFRelease(na);
        }
        CFRelease(info);
        LOG("registered %s -> %d (rating %d)", codecs[i].idc, (int)st, rating);
        if (first) first = st;
    }
    CFRelease(nr);
    extern void xevtenc_register(int rating, uint64_t gpu);
    xevtenc_register(rating, gpu);
    return first;
}
