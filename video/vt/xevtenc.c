// xevtenc.c: the XeGfx H.264 and HEVC encoder (src/xeenc.c, Vulkan Video on the Intel GPU) as VideoToolbox encoders.
// The encoder object, the property list and the registration follow NullMoth's vendor/nvenc/vt/nvencvt.c (mickys/nvenc,
// MIT, third_party/LICENSE.nvenc), cut down to IDR and P pictures with synchronous output.
// Registered by NMXVT_Register (xevt.c). Environment: XEVT_LOG=1 logs to stderr; XEVT_NO_ENC=1, XEVT_NO_H264ENC=1 and
// XEVT_NO_HEVCENC=1 leave the encoders out.
#include "../src/xeenc.h"
#include <Accelerate/Accelerate.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <execinfo.h>
#include <dlfcn.h>
#include <os/log.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct CMBaseProtocolVTable CMBaseProtocolVTable;
typedef struct CMBaseProtocolTable CMBaseProtocolTable;
#include "../third_party/webkit-spi/CMBaseObjectSPI.h"

typedef CMBaseObjectRef EncRef;
typedef void *VTEncoderSessionRef;
typedef void *VTEncoderFrameRef;
extern CMBaseClassID VTVideoEncoderGetClassID(void);
extern OSStatus VTEncoderSessionEmitEncodedFrame(VTEncoderSessionRef, VTEncoderFrameRef, OSStatus, VTEncodeInfoFlags, CMSampleBufferRef);
extern OSStatus VTEncoderSessionSetPixelBufferAttributes(VTEncoderSessionRef, CFDictionaryRef);
#pragma pack(push, 4)
typedef struct {
    uint32_t version;
    OSStatus (*startSession)(EncRef, VTEncoderSessionRef, CMVideoDimensions);
    OSStatus (*encodeFrame)(EncRef, VTEncoderFrameRef, CVImageBufferRef, CMTime, CMTime, CFDictionaryRef, VTEncodeInfoFlags *);
    OSStatus (*completeFrames)(EncRef, CMTime);
    OSStatus (*copySupportedPropertyDictionary)(EncRef, CFDictionaryRef *);
    void *reserved[8];
} EncoderClass;
#pragma pack(pop)
typedef struct { CMBaseVTable base; const EncoderClass *encoderClass; } EncoderVTable;

static bool gLog;
static os_log_t xlog(void) { static os_log_t l; static dispatch_once_t o; dispatch_once(&o, ^{ l = os_log_create("org.xegfx.video", "xevtenc"); }); return l; }
#define LOG(...) do { char b_[512]; snprintf(b_, sizeof b_, __VA_ARGS__); os_log(xlog(), "xevtenc: %{public}s", b_); \
                      if (gLog) fprintf(stderr, "xevtenc: %s\n", b_); } while (0)
static void enc_err(const char *m) { LOG("encoder: %s", m); }

typedef struct {
    pthread_mutex_t lock;
    VTEncoderSessionRef session;
    int w, h;
    bool hevc, ten, fullRange, failed;
    int h264Profile; int entropy;        // entropy: 0 CAVLC, 1 CABAC, -1 not set
    int bitrate, maxRate, maxKey; double maxKeySec, fps, quality;   // quality < 0: not set
    bool fpsKnown, cbr, realTime, lowLatency;
    int colour[3];                       // H.273 codes, 0 = not given
    CMTime firstPts; unsigned frames;
    CMTime lastKey;
    XeEnc *enc; CMVideoFormatDescriptionRef fmt;
    uint8_t *yuv; vImage_ARGBToYpCbCr conv; int convMatrix;   // BGRA input, converted here
    double ms; size_t bytes;
} State;
static State *state(EncRef e) { return *(State **)CMBaseObjectGetDerivedStorage(e); }

static const struct { int kind, code; const CFStringRef *str; } gColour[] = {
    { 0, 1, &kCVImageBufferColorPrimaries_ITU_R_709_2 }, { 0, 5, &kCVImageBufferColorPrimaries_EBU_3213 }, { 0, 6, &kCVImageBufferColorPrimaries_SMPTE_C },
    { 0, 9, &kCVImageBufferColorPrimaries_ITU_R_2020 }, { 0, 11, &kCVImageBufferColorPrimaries_DCI_P3 }, { 0, 12, &kCVImageBufferColorPrimaries_P3_D65 },
    { 1, 1, &kCVImageBufferTransferFunction_ITU_R_709_2 }, { 1, 7, &kCVImageBufferTransferFunction_SMPTE_240M_1995 }, { 1, 8, &kCVImageBufferTransferFunction_Linear },
    { 1, 13, &kCVImageBufferTransferFunction_sRGB }, { 1, 14, &kCVImageBufferTransferFunction_ITU_R_2020 }, { 1, 16, &kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ },
    { 1, 18, &kCVImageBufferTransferFunction_ITU_R_2100_HLG },
    { 2, 1, &kCVImageBufferYCbCrMatrix_ITU_R_709_2 }, { 2, 6, &kCVImageBufferYCbCrMatrix_ITU_R_601_4 }, { 2, 7, &kCVImageBufferYCbCrMatrix_SMPTE_240M_1995 },
    { 2, 9, &kCVImageBufferYCbCrMatrix_ITU_R_2020 } };
#define NCOLOUR (sizeof gColour / sizeof gColour[0])
static int colour_code(int kind, CFTypeRef v)
{
    if (v && CFGetTypeID(v) == CFStringGetTypeID())
        for (size_t i = 0; i < NCOLOUR; i++) if (gColour[i].kind == kind && CFEqual(v, *gColour[i].str)) return gColour[i].code;
    return 0;
}
static CFStringRef colour_str(int kind, int code)
{
    for (size_t i = 0; i < NCOLOUR; i++) if (gColour[i].kind == kind && gColour[i].code == code) return *gColour[i].str;
    return NULL;
}
static double num(CFTypeRef v, double dflt)
{
    double f = dflt;
    if (v && CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue(v, kCFNumberDoubleType, &f);
    return f;
}
static bool boolean(CFTypeRef v) { return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v); }
static int clampi(double x) { return x > 2e9 ? 2000000000 : x < 0 ? 0 : (int)x; }

// ---- properties ----
static CFArrayRef profiles(bool hevc)
{
    static CFArrayRef list[2]; static dispatch_once_t once;
    dispatch_once(&once, ^{
        CFMutableArrayRef h = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks), v = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        static const char *prof[] = { "Baseline", "Main", "High" };
        static const char *lev[] = { "1_3", "3_0", "3_1", "3_2", "4_0", "4_1", "4_2", "5_0", "5_1", "5_2", "AutoLevel" };
        for (int i = 0; i < 3; i++) for (int j = 0; j < 11; j++) {
            CFStringRef x = CFStringCreateWithFormat(NULL, NULL, CFSTR("H264_%s_%s"), prof[i], lev[j]); CFArrayAppendValue(h, x); CFRelease(x);
        }
        CFArrayAppendValue(h, CFSTR("H264_ConstrainedBaseline_AutoLevel")); CFArrayAppendValue(h, CFSTR("H264_ConstrainedHigh_AutoLevel"));
        CFArrayAppendValue(v, kVTProfileLevel_HEVC_Main_AutoLevel); CFArrayAppendValue(v, kVTProfileLevel_HEVC_Main10_AutoLevel);
        list[0] = h; list[1] = v;
    });
    return list[hevc];
}
static CFDictionaryRef supported(void)
{
    static CFDictionaryRef d; static dispatch_once_t once;
    dispatch_once(&once, ^{
        CFMutableDictionaryRef m = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        const struct { CFStringRef key, type; bool ro; } p[] = {
            { kVTCompressionPropertyKey_AverageBitRate, kVTPropertyType_Number }, { kVTCompressionPropertyKey_MaxKeyFrameInterval, kVTPropertyType_Number },
            { kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, kVTPropertyType_Number }, { kVTCompressionPropertyKey_ExpectedFrameRate, kVTPropertyType_Number },
            { kVTCompressionPropertyKey_Quality, kVTPropertyType_Number }, { kVTCompressionPropertyKey_ConstantBitRate, kVTPropertyType_Number },
            { kVTCompressionPropertyKey_RealTime, kVTPropertyType_Boolean }, { kVTVideoEncoderSpecification_EnableLowLatencyRateControl, kVTPropertyType_Boolean },
            { kVTCompressionPropertyKey_AllowFrameReordering, kVTPropertyType_Boolean }, { kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kVTPropertyType_Boolean },
            { kVTCompressionPropertyKey_ProfileLevel, kVTPropertyType_Enumeration }, { kVTCompressionPropertyKey_H264EntropyMode, kVTPropertyType_Enumeration },
            { kVTCompressionPropertyKey_DataRateLimits, kVTPropertyType_Enumeration }, { kVTCompressionPropertyKey_ColorPrimaries, kVTPropertyType_Enumeration },
            { kVTCompressionPropertyKey_TransferFunction, kVTPropertyType_Enumeration }, { kVTCompressionPropertyKey_YCbCrMatrix, kVTPropertyType_Enumeration },
            { kVTCompressionPropertyKey_NumberOfPendingFrames, kVTPropertyType_Number, true },
            { kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, kVTPropertyType_Boolean, true } };
        for (size_t i = 0; i < sizeof p / sizeof p[0]; i++) {
            const void *k[] = { kVTPropertyTypeKey, kVTPropertyReadWriteStatusKey }, *v[] = { p[i].type, p[i].ro ? kVTPropertyReadWriteStatus_ReadOnly : kVTPropertyReadWriteStatus_ReadWrite };
            CFDictionaryRef q = CFDictionaryCreate(NULL, k, v, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            CFDictionarySetValue(m, p[i].key, q); CFRelease(q);
        }
        d = m;
    });
    return d;
}

// the input formats: NV12 and BGRA (converted here: VideoToolbox does it through Metal, 150 ms per 1080p picture), or P010
// for Main 10; VideoToolbox converts anything else to one of these
static OSStatus set_pixel_attrs(State *s)
{
    if (!s->session) return noErr;
    const int bgra = kCVPixelFormatType_32BGRA, nf = s->ten ? 2 : 3;
    const int f[2] = { s->ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                       s->ten ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarFullRange };
    CFNumberRef n[5] = { CFNumberCreate(NULL, kCFNumberIntType, &f[0]), CFNumberCreate(NULL, kCFNumberIntType, &f[1]), CFNumberCreate(NULL, kCFNumberIntType, &bgra),
                         CFNumberCreate(NULL, kCFNumberIntType, &s->w), CFNumberCreate(NULL, kCFNumberIntType, &s->h) };
    CFArrayRef fmts = CFArrayCreate(NULL, (const void **)n, nf, &kCFTypeArrayCallBacks);
    CFDictionaryRef ios = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *k[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey, kCVPixelBufferIOSurfacePropertiesKey };
    const void *v[] = { fmts, n[3], n[4], ios };
    CFDictionaryRef a = CFDictionaryCreate(NULL, k, v, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const OSStatus st = VTEncoderSessionSetPixelBufferAttributes(s->session, a);
    CFRelease(a); CFRelease(ios); CFRelease(fmts); for (int i = 0; i < 5; i++) CFRelease(n[i]);
    return st;
}

static OSStatus b_setProperty(CMBaseObjectRef o, CFStringRef key, CFTypeRef v)
{
    State *s = state(o); OSStatus st = noErr;
    pthread_mutex_lock(&s->lock);
    if (CFEqual(key, kVTCompressionPropertyKey_AverageBitRate)) { s->bitrate = clampi(num(v, 0)); s->cbr = false; }
    else if (CFEqual(key, kVTCompressionPropertyKey_ConstantBitRate)) { s->bitrate = clampi(num(v, 0)); s->cbr = s->bitrate > 0; }
    else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameInterval)) s->maxKey = clampi(num(v, 0));
    else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration)) s->maxKeySec = num(v, 0);
    else if (CFEqual(key, kVTCompressionPropertyKey_ExpectedFrameRate)) { const double f = num(v, 0); if (f >= 1 && f <= 1000) { s->fps = f; s->fpsKnown = true; } }
    else if (CFEqual(key, kVTCompressionPropertyKey_Quality)) s->quality = num(v, -1);
    else if (CFEqual(key, kVTCompressionPropertyKey_RealTime)) s->realTime = boolean(v);
    else if (CFEqual(key, kVTVideoEncoderSpecification_EnableLowLatencyRateControl)) s->lowLatency = boolean(v);
    else if (CFEqual(key, kVTCompressionPropertyKey_ProfileLevel)) {
        CFArrayRef l = profiles(s->hevc); char pr[64] = "";
        if (!v || CFGetTypeID(v) != CFStringGetTypeID() || !CFArrayContainsValue(l, CFRangeMake(0, CFArrayGetCount(l)), v)) st = kVTPropertyNotSupportedErr;
        else if (s->hevc) { const bool ten = CFEqual(v, kVTProfileLevel_HEVC_Main10_AutoLevel); if (ten != s->ten && !s->enc) { s->ten = ten; set_pixel_attrs(s); } }
        else { CFStringGetCString(v, pr, sizeof pr, kCFStringEncodingUTF8); s->h264Profile = strstr(pr, "Baseline") ? 66 : strstr(pr, "High") ? 100 : 77; }
    }
    else if (CFEqual(key, kVTCompressionPropertyKey_H264EntropyMode)) { if (v && CFGetTypeID(v) == CFStringGetTypeID()) s->entropy = CFEqual(v, kVTH264EntropyMode_CABAC) ? 1 : 0; }
    else if (CFEqual(key, kVTCompressionPropertyKey_DataRateLimits)) {   // [bytes, seconds, ...]: the first pair caps the rate
        s->maxRate = 0;
        if (v && CFGetTypeID(v) == CFArrayGetTypeID() && CFArrayGetCount(v) >= 2) {
            const double b = num(CFArrayGetValueAtIndex(v, 0), 0), sec = num(CFArrayGetValueAtIndex(v, 1), 0);
            if (b > 0 && sec > 0) s->maxRate = clampi(b * 8 / sec);
        }
    }
    else if (CFEqual(key, kVTCompressionPropertyKey_ColorPrimaries)) s->colour[0] = colour_code(0, v);
    else if (CFEqual(key, kVTCompressionPropertyKey_TransferFunction)) s->colour[1] = colour_code(1, v);
    else if (CFEqual(key, kVTCompressionPropertyKey_YCbCrMatrix)) s->colour[2] = colour_code(2, v);
    else if (CFEqual(key, kVTCompressionPropertyKey_AllowFrameReordering) || CFEqual(key, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality)) { /* no B pictures, one speed */ }
    else st = kVTPropertyNotSupportedErr;
    pthread_mutex_unlock(&s->lock);
    if (gLog) { char k[96] = ""; CFStringGetCString(key, k, sizeof k, kCFStringEncodingUTF8); LOG("set %s -> %d", k, (int)st); }
    return st;
}
static OSStatus b_copyProperty(CMBaseObjectRef o, CFStringRef key, CFAllocatorRef al, void *out)
{
    State *s = state(o); CFTypeRef v = NULL; const int zero = 0;
#define NUM(t, x) CFNumberCreate(al, t, &(x))
    if (CFEqual(key, kVTCompressionPropertyKey_AverageBitRate)) v = NUM(kCFNumberIntType, s->bitrate);
    else if (CFEqual(key, kVTCompressionPropertyKey_ConstantBitRate)) v = s->cbr ? NUM(kCFNumberIntType, s->bitrate) : NUM(kCFNumberIntType, zero);
    else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameInterval)) v = NUM(kCFNumberIntType, s->maxKey);
    else if (CFEqual(key, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration)) v = NUM(kCFNumberDoubleType, s->maxKeySec);
    else if (CFEqual(key, kVTCompressionPropertyKey_ExpectedFrameRate)) v = NUM(kCFNumberDoubleType, s->fps);
    else if (CFEqual(key, kVTCompressionPropertyKey_Quality) && s->quality >= 0) v = NUM(kCFNumberDoubleType, s->quality);
    else if (CFEqual(key, kVTCompressionPropertyKey_RealTime)) v = CFRetain(s->realTime ? kCFBooleanTrue : kCFBooleanFalse);
    else if (CFEqual(key, kVTVideoEncoderSpecification_EnableLowLatencyRateControl)) v = CFRetain(s->lowLatency ? kCFBooleanTrue : kCFBooleanFalse);
    else if (CFEqual(key, kVTCompressionPropertyKey_AllowFrameReordering) || CFEqual(key, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality)) v = CFRetain(kCFBooleanFalse);
    else if (CFEqual(key, kVTCompressionPropertyKey_ProfileLevel)) v = CFRetain(s->hevc ? (s->ten ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel)
        : s->h264Profile == 66 ? kVTProfileLevel_H264_Baseline_AutoLevel : s->h264Profile == 77 ? kVTProfileLevel_H264_Main_AutoLevel : kVTProfileLevel_H264_High_AutoLevel);
    else if (CFEqual(key, kVTCompressionPropertyKey_H264EntropyMode) && !s->hevc) v = CFRetain(s->entropy == 0 || s->h264Profile == 66 ? kVTH264EntropyMode_CAVLC : kVTH264EntropyMode_CABAC);
    else if (CFEqual(key, kVTCompressionPropertyKey_NumberOfPendingFrames)) v = NUM(kCFNumberIntType, zero);
    else if (CFEqual(key, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder)) v = CFRetain(kCFBooleanTrue);
    else for (int k = 0; k < 3; k++) {
        const CFStringRef ck[3] = { kVTCompressionPropertyKey_ColorPrimaries, kVTCompressionPropertyKey_TransferFunction, kVTCompressionPropertyKey_YCbCrMatrix };
        if (CFEqual(key, ck[k]) && colour_str(k, s->colour[k])) v = CFRetain(colour_str(k, s->colour[k]));
    }
#undef NUM
    if (!v) return kCMBaseObjectError_ValueNotAvailable;
    *(CFTypeRef *)out = v;
    return noErr;
}

// ---- encoding ----
static OSStatus e_startSession(EncRef e, VTEncoderSessionRef session, CMVideoDimensions d)
{
    State *s = state(e);
    s->session = session; s->w = d.width; s->h = d.height;
    if (d.width < 128 || d.height < 128 || d.width > 4096 || d.height > 4096 || (d.width | d.height) & 1) {
        LOG("startSession %dx%d: size not supported", d.width, d.height); return kVTCouldNotFindVideoEncoderErr;
    }
    const OSStatus st = set_pixel_attrs(s);
    LOG("startSession %s %dx%d -> %d", s->hevc ? "HEVC" : "H.264", s->w, s->h, (int)st);
    return st;
}

static void rates(const State *s, uint32_t *avg, uint32_t *max)
{
    const double fps = s->fps > 0 ? s->fps : 30;
    double a = s->bitrate > 0 ? s->bitrate : s->maxRate > 0 ? s->maxRate : (double)s->w * s->h * fps * (s->hevc ? 0.07 : 0.1);
    if (a < 64000) a = 64000;
    if (a > 160e6) a = 160e6;
    double m = s->cbr || s->realTime || s->lowLatency ? a : a * 1.5;
    if (s->maxRate > 0) { m = s->maxRate; if (a > m) a = m; }
    if (m > 160e6) m = 160e6;
    *avg = (uint32_t)a; *max = (uint32_t)m;
}

static OSStatus open_encoder(State *s)
{
    XeEncCfg c = { .codec = s->hevc ? XEENC_HEVC : XEENC_H264, .w = (unsigned)s->w, .h = (unsigned)s->h, .bitDepth = s->ten ? 10 : 8,
        .fpsNum = (unsigned)(s->fps * 1000 + 0.5), .fpsDen = 1000, .fullRange = s->fullRange, .h264Profile = s->h264Profile, .cavlc = s->entropy == 0,
        .primaries = (uint8_t)(s->colour[0] ? s->colour[0] : 2), .transfer = (uint8_t)(s->colour[1] ? s->colour[1] : 2), .matrix = (uint8_t)(s->colour[2] ? s->colour[2] : 2) };
    if (!s->bitrate && !s->maxRate && s->quality >= 0) {   // Quality alone: constant QP, 1.0 -> 18, 0.5 -> 28, 0 -> 38
        c.rc = XEENC_CQP; c.qp = (int)(38 - 20 * (s->quality > 1 ? 1 : s->quality) + 0.5);
    } else { rates(s, &c.bitrate, &c.maxBitrate); c.rc = c.maxBitrate > c.bitrate ? XEENC_VBR : XEENC_CBR; }
    s->enc = xeenc_open(&c);   // key pictures are asked for one by one (interval and duration), so no gop here
    if (!s->enc) return kVTVideoEncoderMalfunctionErr;
    size_t n; const uint8_t *h = xeenc_headers(s->enc, &n);
    const uint8_t *ps[3]; size_t pl[3]; int cnt = 0;
    for (size_t i = 0; i + 4 <= n; i++) if (!h[i] && !h[i + 1] && (h[i + 2] == 1 || (!h[i + 2] && h[i + 3] == 1))) {
        if (cnt) pl[cnt - 1] = (size_t)(h + i - ps[cnt - 1]);
        i += h[i + 2] == 1 ? 2 : 3;
        if (cnt == 3) return kVTVideoEncoderMalfunctionErr;
        ps[cnt++] = h + i + 1;
    }
    if (cnt != (s->hevc ? 3 : 2)) { LOG("%d parameter sets", cnt); return kVTVideoEncoderMalfunctionErr; }
    pl[cnt - 1] = (size_t)(h + n - ps[cnt - 1]);
    const OSStatus st = s->hevc ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, 3, ps, pl, 4, NULL, &s->fmt)
                                : CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, 2, ps, pl, 4, &s->fmt);
    LOG("open %s%s %dx%d, %.2f fps, %s %u/%u kbit/s qp %d, profile %d -> %d", s->hevc ? "HEVC" : "H.264", s->ten ? " 10-bit" : "", s->w, s->h, s->fps,
        c.rc == XEENC_CQP ? "CQP" : c.rc == XEENC_CBR ? "CBR" : "VBR", c.bitrate / 1000, c.maxBitrate / 1000, c.qp, s->h264Profile, (int)st);
    return st;
}

static OSStatus emit(State *s, VTEncoderFrameRef frame, CMTime pts, CMTime dur, const uint8_t *d, size_t n, bool idr)
{
    if (n < 5 || d[0] || d[1] || d[2] || d[3] != 1) return kVTVideoEncoderMalfunctionErr;   // one slice NAL behind one start code
    uint8_t *buf = malloc(n); if (!buf) return kVTAllocationFailedErr;
    memcpy(buf, d, n);
    const uint32_t l = (uint32_t)n - 4; buf[0] = l >> 24; buf[1] = l >> 16; buf[2] = l >> 8; buf[3] = l;
    CMBlockBufferRef bb = NULL; CMSampleBufferRef sb = NULL;
    OSStatus st = CMBlockBufferCreateWithMemoryBlock(NULL, buf, n, kCFAllocatorMalloc, NULL, 0, n, 0, &bb);
    if (st) { free(buf); return st; }
    const CMSampleTimingInfo ti = { .duration = dur, .presentationTimeStamp = pts, .decodeTimeStamp = kCMTimeInvalid };
    st = CMSampleBufferCreateReady(NULL, bb, s->fmt, 1, 1, &ti, 1, &n, &sb);
    if (!st) {
        CFMutableDictionaryRef a = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(sb, true), 0);
        if (!idr) CFDictionarySetValue(a, kCMSampleAttachmentKey_NotSync, kCFBooleanTrue);   // absent on a key picture, as Apple's encoders do
        CFDictionarySetValue(a, kCMSampleAttachmentKey_DependsOnOthers, idr ? kCFBooleanFalse : kCFBooleanTrue);
        VTEncoderSessionEmitEncodedFrame(s->session, frame, noErr, 0, sb);
        CFRelease(sb);
    }
    CFRelease(bb);
    return st;
}

// BGRA to video-range NV12 in s->yuv
static int convert_bgra(State *s, CVImageBufferRef img)
{
    const size_t w = (size_t)s->w, h = (size_t)s->h; const int m = s->colour[2] == 6 ? 6 : 1;
    if (!s->yuv && !(s->yuv = malloc(w * h * 3 / 2))) return -1;
    if (s->convMatrix != m) {
        const vImage_YpCbCrPixelRange pr = { 16, 128, 235, 240, 235, 16, 240, 16 };
        if (vImageConvert_ARGBToYpCbCr_GenerateConversion(m == 6 ? kvImage_ARGBToYpCbCrMatrix_ITU_R_601_4 : kvImage_ARGBToYpCbCrMatrix_ITU_R_709_2, &pr, &s->conv,
                kvImageARGB8888, kvImage420Yp8_CbCr8, kvImageNoFlags) != kvImageNoError) return -1;
        s->convMatrix = m;
    }
    const vImage_Buffer src = { CVPixelBufferGetBaseAddress(img), h, w, CVPixelBufferGetBytesPerRow(img) }, y = { s->yuv, h, w, w }, c = { s->yuv + w * h, h / 2, w / 2, w };
    static const uint8_t bgra[4] = { 3, 2, 1, 0 };
    return vImageConvert_ARGB8888To420Yp8_CbCr8(&src, &y, &c, &s->conv, bgra, kvImageNoFlags) == kvImageNoError ? 0 : -1;
}

static OSStatus e_encodeFrame(EncRef e, VTEncoderFrameRef frame, CVImageBufferRef img, CMTime pts, CMTime dur, CFDictionaryRef props, VTEncodeInfoFlags *info)
{
    State *s = state(e); OSStatus st = noErr;
    pthread_mutex_lock(&s->lock);
    const OSType pf = CVPixelBufferGetPixelFormatType(img);
    const bool nv12 = pf == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange || pf == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
    const bool p010 = pf == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange || pf == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    const bool bgra = pf == kCVPixelFormatType_32BGRA;
    if (!s->enc && !s->failed) {   // the first picture settles range, colour and frame rate
        s->fullRange = pf == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange || pf == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
        const CFStringRef keys[3] = { kCVImageBufferColorPrimariesKey, kCVImageBufferTransferFunctionKey, kCVImageBufferYCbCrMatrixKey };
        for (int k = 0; k < 3; k++) if (!s->colour[k]) { CFTypeRef a = CVBufferCopyAttachment(img, keys[k], NULL); s->colour[k] = colour_code(k, a); if (a) CFRelease(a); }
        if (bgra && s->colour[2] != 6) s->colour[2] = 1;   // the matrix convert_bgra uses
        const double d = CMTIME_IS_NUMERIC(dur) ? CMTimeGetSeconds(dur) : 0;
        if (!s->fpsKnown && d > 0.001 && d < 1) { s->fps = 1 / d; s->fpsKnown = true; }
        s->firstPts = pts;
        if ((st = open_encoder(s))) { s->failed = true; LOG("open failed: %d", (int)st); }
    } else if (!s->fpsKnown && s->frames == 1 && CMTIME_IS_NUMERIC(pts) && CMTIME_IS_NUMERIC(s->firstPts)) {
        const double d = CMTimeGetSeconds(CMTimeSubtract(pts, s->firstPts));
        if (d > 0.001 && d < 1) s->fps = 1 / d;
        s->fpsKnown = true;
    }
    if (s->failed) st = kVTVideoEncoderMalfunctionErr;
    else if (!(s->ten ? p010 : nv12 || (bgra && !s->fullRange)) || CVPixelBufferGetWidth(img) != (size_t)s->w || CVPixelBufferGetHeight(img) != (size_t)s->h) st = kVTPixelTransferNotSupportedErr;
    if (!st) {
        uint32_t avg, max; rates(s, &avg, &max);
        xeenc_set_rate(s->enc, avg, max, (unsigned)(s->fps * 1000 + 0.5), 1000);   // nothing when unchanged
        bool key = props && boolean(CFDictionaryGetValue(props, kVTEncodeFrameOptionKey_ForceKeyFrame));
        const int every = s->maxKey > 0 ? s->maxKey : s->maxKeySec > 0 ? 0 : 240;
        if (every > 0 && s->frames && s->frames % (unsigned)every == 0) key = true;
        if (s->maxKeySec > 0 && CMTIME_IS_NUMERIC(pts) && CMTIME_IS_NUMERIC(s->lastKey) && CMTimeGetSeconds(CMTimeSubtract(pts, s->lastKey)) >= s->maxKeySec - 1e-4) key = true;
        CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
        const uint8_t *out = NULL; size_t n = 0; bool idr = false; double ms = 0;
        const size_t w = (size_t)s->w;
        const int r = bgra ? convert_bgra(s, img) || xeenc_frame(s->enc, s->yuv, w, s->yuv + w * (size_t)s->h, w, key, &out, &n, &idr, &ms)
                    : xeenc_frame(s->enc, CVPixelBufferGetBaseAddressOfPlane(img, 0), CVPixelBufferGetBytesPerRowOfPlane(img, 0),
                                  CVPixelBufferGetBaseAddressOfPlane(img, 1), CVPixelBufferGetBytesPerRowOfPlane(img, 1), key, &out, &n, &idr, &ms);
        CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
        if (r) { st = kVTVideoEncoderMalfunctionErr; s->failed = true; }
        else { if (idr) s->lastKey = pts; s->frames++; s->ms += ms; s->bytes += n; st = emit(s, frame, pts, dur, out, n, idr); }
    }
    if (st) VTEncoderSessionEmitEncodedFrame(s->session, frame, st, 0, NULL);
    pthread_mutex_unlock(&s->lock);
    if (info) *info = 0;
    return st;
}
static OSStatus e_completeFrames(EncRef e, CMTime until) { (void)e; (void)until; return noErr; }   // output is synchronous
static OSStatus e_copySupported(EncRef e, CFDictionaryRef *out) { (void)e; *out = CFRetain(supported()); return noErr; }

static OSStatus b_invalidate(CMBaseObjectRef o)
{
    State *s = state(o); if (!s) return noErr;
    pthread_mutex_lock(&s->lock);
    if (s->frames) LOG("%u pictures, %.2f ms and %zu bytes each", s->frames, s->ms / s->frames, s->bytes / s->frames);
    s->frames = 0; s->failed = true;
    xeenc_close(s->enc); s->enc = NULL; free(s->yuv); s->yuv = NULL;
    if (s->fmt) { CFRelease(s->fmt); s->fmt = NULL; }
    pthread_mutex_unlock(&s->lock);
    return noErr;
}
static void b_finalize(CMBaseObjectRef o)
{
    State *s = state(o); if (!s) return;
    b_invalidate(o); pthread_mutex_destroy(&s->lock); free(s); *(State **)CMBaseObjectGetDerivedStorage(o) = NULL;
}
static CFStringRef b_desc(CMBaseObjectRef o)
{
    State *s = state(o);
    return s && s->hevc ? CFSTR("XeGfx HEVC encoder (Intel GPU, Vulkan Video)") : CFSTR("XeGfx H.264 encoder (Intel GPU, Vulkan Video)");
}
// the 4-byte pad: see xevt.c
static struct { uint32_t pad; CMBaseClass c; } __attribute__((aligned(8))) gBaseHeld = { 0, { .version = 1, .derivedStorageSize = sizeof(void *),
    .invalidate = b_invalidate, .finalize = b_finalize, .copyDebugDescription = b_desc, .copyProperty = b_copyProperty, .setProperty = b_setProperty } };
static const struct { uint32_t pad; EncoderClass c; } __attribute__((aligned(8))) gEncHeld = { 0, { .version = 1, .startSession = e_startSession,
    .encodeFrame = e_encodeFrame, .completeFrames = e_completeFrames, .copySupportedPropertyDictionary = e_copySupported } };
static const EncoderVTable gVT = { .base = { NULL, &gBaseHeld.c }, .encoderClass = &gEncHeld.c };

static OSStatus create_instance(FourCharCode codec, CFAllocatorRef al, EncRef *out)
{
    if (codec != kCMVideoCodecType_H264 && codec != kCMVideoCodecType_HEVC) return kVTCouldNotFindVideoEncoderErr;
    CMBaseObjectRef obj = NULL;
    const OSStatus st = CMDerivedObjectCreate(al, &gVT.base, VTVideoEncoderGetClassID(), &obj);
    if (st) return st;
    State *s = calloc(1, sizeof *s);
    if (!s) { CFRelease(obj); return kVTAllocationFailedErr; }
    pthread_mutex_init(&s->lock, NULL);
    s->hevc = codec == kCMVideoCodecType_HEVC; s->entropy = -1; s->quality = -1; s->fps = 30; s->lastKey = kCMTimeInvalid; s->firstPts = kCMTimeInvalid;
    *(State **)CMBaseObjectGetDerivedStorage(obj) = s;
    *out = obj;
    return noErr;
}

// VideoToolbox lists the Metal devices while it creates a compression session, and that loads this library in a process with no
// Metal device of its own (a command-line tool). The session being created already has Apple's encoder and the next one would
// get ours: ffmpeg takes the parameter sets from one session and the frames from another, and the file would not decode. Such a
// process keeps Apple's encoders. XEVT_LATE=1 registers anyway. (The same check as NullMoth's libnvencvt.)
static bool inside_session_create(void)
{
    void *bt[64];
    const int n = backtrace(bt, 64);
    for (int i = 0; i < n; i++) {
        Dl_info di;
        if (dladdr(bt[i], &di) && di.dli_sname && strstr(di.dli_sname, "VTCompressionSessionCreate")) return true;
    }
    return false;
}

// gpu: the registry ID of this GPU's Metal device (0: unknown), so that a client can ask for it (PreferredEncoderGPURegistryID)
void xevtenc_register(int rating, uint64_t gpu)
{
    gLog = getenv("XEVT_LOG") != NULL;
    if (getenv("XEVT_NO_ENC")) return;
    if (!getenv("XEVT_LATE") && inside_session_create()) { LOG("loaded inside VTCompressionSessionCreate (%s): no encoders here", getprogname()); return; }
    xeenc_log = enc_err;
    typedef OSStatus (*RegFn)(FourCharCode, CFDictionaryRef, void *);
    RegFn reg = (RegFn)dlsym(RTLD_DEFAULT, "VTRegisterVideoEncoderWithInfo");
    if (!reg) { LOG("VTRegisterVideoEncoderWithInfo not found"); return; }
    const struct { FourCharCode c; CFStringRef id, name; const char *off; } codecs[] = {
        { kCMVideoCodecType_H264, CFSTR("org.xegfx.videoencoder.avc"), CFSTR("XeGfx - H.264 - Intel GPU"), "XEVT_NO_H264ENC" },
        { kCMVideoCodecType_HEVC, CFSTR("org.xegfx.videoencoder.hevc"), CFSTR("XeGfx - HEVC - Intel GPU"), "XEVT_NO_HEVCENC" } };
    CFNumberRef nr = CFNumberCreate(NULL, kCFNumberIntType, &rating);
    const void *bl[] = { kCFBooleanTrue, kCFBooleanFalse };
    CFArrayRef both = CFArrayCreate(NULL, bl, 2, &kCFTypeArrayCallBacks);
    for (int i = 0; i < 2; i++) {
        if (getenv(codecs[i].off)) continue;
        // the profiles we produce: VideoToolbox gives other ones (4:2:2, 4:4:4...) to another encoder
        const void *sk[] = { kVTCompressionPropertyKey_ProfileLevel, kVTVideoEncoderSpecification_EnableLowLatencyRateControl }, *sv[] = { profiles(i == 1), both };
        CFDictionaryRef sel = CFDictionaryCreate(NULL, sk, sv, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        const void *k[] = { CFSTR("CMClassImplementationID"), CFSTR("CMClassImplementationName"), CFSTR("VTRating"), CFSTR("VTIsHardwareAccelerated"),
                            kVTVideoEncoderList_SupportedSelectionProperties };
        const void *v[] = { codecs[i].id, codecs[i].name, nr, kCFBooleanTrue, sel };
        CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        for (int q = 0; q < 5; q++) CFDictionarySetValue(d, k[q], v[q]);
        if (gpu) {
            CFNumberRef g = CFNumberCreate(NULL, kCFNumberSInt64Type, &gpu);
            CFDictionarySetValue(d, CFSTR("VTEncoderMetalRegistryID"), g);
            CFRelease(g);
        }
        LOG("registered %s encoder -> %d (rating %d)", i ? "HEVC" : "H.264", (int)reg(codecs[i].c, d, (void *)create_instance), rating);
        CFRelease(d); CFRelease(sel);
    }
    CFRelease(both); CFRelease(nr);
}
