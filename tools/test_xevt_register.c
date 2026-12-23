// How libnmxvt registers its codecs (video/vt), against the real VideoToolbox. Argument: libnmxvt.dylib. "open" as second
// argument also creates one H.264 decode session on this Mac's Intel GPU, asked for by its registry ID.
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <IOKit/IOKitLib.h>
#include <VideoToolbox/VideoToolbox.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int fails;
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }
static int encoders(void)   // how many of ours VideoToolbox lists
{
    CFArrayRef l = NULL; int n = 0;
    VTCopyVideoEncoderList(NULL, &l);
    for (CFIndex i = 0; l && i < CFArrayGetCount(l); i++) {
        CFDictionaryRef d = CFArrayGetValueAtIndex(l, i);
        if (!CFStringHasPrefix(CFDictionaryGetValue(d, kVTVideoEncoderList_EncoderID), CFSTR("org.xegfx."))) continue;
        n++;
    }
    if (l) CFRelease(l);
    return n;
}
typedef int32_t (*Register)(int);
// a caller whose name the library takes for VideoToolbox's: the plugin is loaded from there in a command-line tool
__attribute__((noinline, visibility("default"))) int32_t stand_in_VTCompressionSessionCreate(Register r) { const int32_t s = r(1200); __asm__(""); return s; }
static void cb(void *a, void *b, OSStatus s, VTDecodeInfoFlags f, CVImageBufferRef i, CMTime x, CMTime y) { (void)a; (void)b; (void)s; (void)f; (void)i; (void)x; (void)y; }
int main(int argc, char **argv)
{
    setenv("NMXVT", "0", 1);   // the installed one stays out
    Register r = (Register)dlsym(dlopen(argv[1], RTLD_NOW | RTLD_LOCAL), "NMXVT_Register");
    if (!r) { printf("FAIL no NMXVT_Register: %s\n", dlerror()); return 1; }
    check("none before registering", encoders() == 0);
    check("inside a session's creation: the decoders register", stand_in_VTCompressionSessionCreate(r) == 0);
    check("inside a session's creation: no encoders", encoders() == 0);
    check("outside: registers", r(1200) == 0);
    check("outside: H.264 and HEVC encoders", encoders() == 2);
    uint64_t gpuID = 0;   // VideoToolbox's list does not tell the GPU of a codec registered this way
    io_service_t a = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching("NMXAccel"));
    if (a) { IORegistryEntryGetRegistryEntryID(a, &gpuID); IOObjectRelease(a); }
    if (argc > 2 && gpuID) {
        static const uint8_t s[] = { 0x67, 0x42, 0, 0x1f, 0x96, 0x54, 0x02, 0x80, 0x2d, 0xc8 }, p[] = { 0x68, 0xce, 0x3c, 0x80 };
        CMVideoFormatDescriptionRef f = NULL; CMVideoFormatDescriptionCreateFromH264ParameterSets(0, 2, (const uint8_t *[]){ s, p }, (size_t[]){ sizeof s, sizeof p }, 4, &f);
        for (int k = 0; k < 2; k++) {
            const uint64_t id = k ? gpuID + 0x1000000 : gpuID;
            CFNumberRef g = CFNumberCreate(0, kCFNumberSInt64Type, &id); const void *key = kVTVideoDecoderSpecification_RequiredDecoderGPURegistryID;
            CFDictionaryRef spec = CFDictionaryCreate(0, &key, (const void **)&g, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            VTDecompressionOutputCallbackRecord c = { cb, NULL }; VTDecompressionSessionRef x = NULL;
            const OSStatus st = VTDecompressionSessionCreate(0, f, spec, NULL, &c, &x);
            printf("     session: %d\n", (int)st);
            check(k ? "a GPU that is not there: no session" : "this GPU, asked for by its ID: a session", k ? x == NULL : x != NULL);
            if (x) { VTDecompressionSessionInvalidate(x); CFRelease(x); }
        }
    }
    return fails != 0;
}
