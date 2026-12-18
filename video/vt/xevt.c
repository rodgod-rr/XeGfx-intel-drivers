// xevt.c: the XeGfx H.264 decoder (src/xeh264dec.c, Vulkan Video on the Intel video engine) as a VideoToolbox decoder.
// The decoder object, the session start and the output are NullMoth's vendor/nvenc/vt/nvencvt_dec.c (mickys/nvenc, MIT,
// third_party/LICENSE.nvenc), cut down to H.264 with synchronous output. Apple's SPI declarations come from WebKit
// (third_party/webkit-spi, BSD).
// Loaded by the XeGfx Metal plugin's libnmxvt hook (plugin/NVMTLDevice.m, nvmtl_nmxvt_register) through NMXVT_Register.
// Environment: XEVT_LOG=1 logs to stderr; XEVT_NO_H264=1 registers nothing.
#include "../src/xeh264dec.h"
#include <CoreFoundation/CoreFoundation.h>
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
    XeH264Dec dec; bool opened;
    int nalLen, w, h;
    CFDictionaryRef colour;
    unsigned frames, errors;
    double tIn, tEngine, tCopy;
    uint8_t *tmp; size_t tmpCap;
} DState;
static DState *dstate(VTVideoDecoderRef o) { return *(DState **)CMBaseObjectGetDerivedStorage(o); }

// ---- base object ----
static OSStatus b_invalidate(CMBaseObjectRef o)
{
    DState *s = dstate(o); if (!s) return noErr;
    pthread_mutex_lock(&s->lock);
    if (s->opened) { xeh264dec_close(&s->dec); s->opened = false; }
    if (s->colour) { CFRelease(s->colour); s->colour = NULL; }
    if (s->frames) LOG("per frame: decodeFrame %.2f ms (engine %.2f, copy %.2f); %u frames, %u errors",
                       s->tIn / s->frames, s->tEngine / s->frames, s->tCopy / s->frames, s->frames, s->errors);
    pthread_mutex_unlock(&s->lock);
    return noErr;
}
static void b_finalize(CMBaseObjectRef o)
{
    DState *s = dstate(o); if (!s) return;
    b_invalidate(o); pthread_mutex_destroy(&s->lock); free(s->tmp); free(s);
    *(DState **)CMBaseObjectGetDerivedStorage(o) = NULL;
}
static CFStringRef b_desc(CMBaseObjectRef o) { (void)o; return CFSTR("XeGfx H.264 decoder (Intel video engine, Vulkan Video)"); }
static OSStatus b_copyProperty(CMBaseObjectRef o, CFStringRef key, CFAllocatorRef al, void *out)
{
    (void)o; (void)al;
    if (CFEqual(key, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder)) { *(CFTypeRef *)out = kCFBooleanTrue; return noErr; }
    return kCMBaseObjectError_ValueNotAvailable;
}
static OSStatus b_setProperty(CMBaseObjectRef o, CFStringRef key, CFTypeRef v) { (void)o; (void)key; (void)v; return noErr; }

// ---- decoder class ----
static OSStatus d_startSession(VTVideoDecoderRef o, VTVideoDecoderSession session, CMVideoFormatDescriptionRef fmt)
{
    DState *s = dstate(o);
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
            CVPixelBufferLockBaseAddress(pb, 0);
            const unsigned w = (unsigned)CVPixelBufferGetWidth(pb), h = (unsigned)CVPixelBufferGetHeight(pb);
            if (xeh264dec_read_nv12(&s->dec, surf, CVPixelBufferGetBaseAddressOfPlane(pb, 0), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
                                    CVPixelBufferGetBaseAddressOfPlane(pb, 1), CVPixelBufferGetBytesPerRowOfPlane(pb, 1),
                                    w < (unsigned)s->dec.cur_w ? w : (unsigned)s->dec.cur_w, h < (unsigned)s->dec.cur_h ? h : (unsigned)s->dec.cur_h))
                res = kVTVideoDecoderMalfunctionErr;
            CVPixelBufferUnlockBaseAddress(pb, 0);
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
    if (codec != kCMVideoCodecType_H264) return kVTCouldNotFindVideoDecoderErr;
    CMBaseObjectRef obj = NULL;
    OSStatus st = CMDerivedObjectCreate(al, &gDVT.base, VTVideoDecoderGetClassID(), &obj);
    if (st) return st;
    DState *s = calloc(1, sizeof *s);
    pthread_mutex_init(&s->lock, NULL);
    *(DState **)CMBaseObjectGetDerivedStorage(obj) = s;
    *out = obj;
    LOG("instance %p", obj);
    return noErr;
}

// Registers the decoders with VideoToolbox, rated `rating` (Apple's software decoders are rated lower).
__attribute__((visibility("default"))) int32_t NMXVT_Register(int rating)
{
    gLog = getenv("XEVT_LOG") != NULL;
    xeh264dec_log = xevt_err;
    if (getenv("XEVT_NO_H264")) return kVTCouldNotFindVideoDecoderErr;
    typedef OSStatus (*RegFn)(FourCharCode, CFDictionaryRef, void *);
    RegFn reg = (RegFn)dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoderWithInfo");
    if (!reg) { LOG("VTRegisterVideoDecoderWithInfo not found"); return kVTCouldNotFindVideoDecoderErr; }
    CFNumberRef nr = CFNumberCreate(NULL, kCFNumberIntType, &rating);
    const void *k[] = { CFSTR("CMClassImplementationID"), CFSTR("CMClassImplementationName"), CFSTR("VTRating"), CFSTR("VTIsHardwareAccelerated") };
    const void *v[] = { CFSTR(DECODER_ID), CFSTR("XeGfx - H.264 - Intel video engine"), nr, kCFBooleanTrue };
    CFDictionaryRef info = CFDictionaryCreate(NULL, k, v, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    OSStatus st = reg(kCMVideoCodecType_H264, info, (void *)create_instance);
    CFRelease(info); CFRelease(nr);
    LOG("registered %s -> %d (rating %d)", DECODER_ID, (int)st, rating);
    return st;
}
