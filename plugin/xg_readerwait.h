// Who waits for the GPU to finish an app's window: the app that drew it, or the compositor that reads it.
// On Intel nothing in the kernel orders WindowServer's read after another process's write, so an app waited for its own GPU work at
// commit and again before "scheduled": with text on screen, about half of each animation step (the CPU could have been drawing the
// next one). Here the app hands a CoreAnimation layer over at once and WindowServer waits, at its own commit, for what it is about to
// read and is still being drawn (nvmtl_busy_tag, which every commit already writes on the surface).
// On unless xe-live says 0, re-read while running. NVMTL_READER_WAITS=0|1 for one process. For tests: 2
// leaves without asking whether the compositor waits, 3 also without looking at who asks for "scheduled"; both must show unfinished frames.
//
// An app leaves its wait to the reader only when all of this holds; otherwise it waits as before:
//  - the compositor said within the last 2 s that it waits (a notify state: none while another GPU's driver composites, or an older
//    plugin does). It goes on waiting for 4 s after the switch is turned off, so no app is left believing it.
//  - every surface the command buffer writes is a CoreAnimation layer's own ("CA Whippet Drawable"), drawn in its own pages. Any other
//    surface may be read with the CPU right after "scheduled", and IOSurfaceLock does not wait for the GPU here.
//  - whoever asks for "scheduled" is CoreAnimation handing the layer over. -[CALayer renderInContext:] and the like ask for it too and then
//    read the layer with the CPU: those wait for the GPU (nvmtl_rw_asked).
//  - none took over 6 ms to finish in the last half second, waited for or not, and fewer than three are on their way: a loaded GPU must
//    not make the compositor wait.
// The 6 ms become three quarters of the fastest display's frame (6.2 ms at 120 Hz, 12.5 at 60), which the
// compositor works out and says, and one late window is not enough: it takes one far too late, or more than one in four late. A window let through late and
// those behind it on the same GPU must not add up to the 30 ms after which the compositor reads anyway, so how many may be on their way (nvmtl_rw_most) and how
// late is forgiven (nvmtl_rw_slow: twice the limit, 15.5 ms at 60 Hz) follow from the limit. In a
// 3840x2160 desktop one window in ten took over 6 ms, so the app was waiting by itself nearly all the time. NVMTL_READER_LATE=<us>
// for one process, 0 the fixed 6 ms.
//
// Safari's pages (on; 2147483648 in xe-live's second number turns only this off; NVMTL_PAGE_LAYERS=0|1 for one process). WebKit's GPU process draws each
// piece of a page ("WebKit LayerBacking") and flushes it, and every flush waited here: 60 to 120 ms in a row when a page with a video
// changes size. The same rules hold, with two differences:
//  - "scheduled" is asked for on the caller's own stack: WebKit itself flushing a piece it is about to hand over goes on; anybody else
//    (WebCore reading pixels back, CoreGraphics changing to the CPU) waits (nvmtl_rw_page_asked).
//  - an update is many small pieces, so not their number is bounded but the GPU time they should still take together (nvmtl_rw_room).
#ifndef XG_READERWAIT_H
#define XG_READERWAIT_H
#include <notify.h>
#include <dlfcn.h>
#include <execinfo.h>
#define NVMTL_RW_NOTE     "org.xegfx.nvmtl.reader-waits"
#define NVMTL_RW_NOTE_LATE "org.xegfx.nvmtl.reader-late"   // state: how long a layer may take, in us; 0 the fixed limit
#define NVMTL_RW_FRESH_NS (2000ull * 1000 * 1000)
#define NVMTL_RW_HOLD_NS  (4000ull * 1000 * 1000)
#define NVMTL_RW_LATE_NS  (6ull * 1000 * 1000)     // a layer that took this long to finish: the app waits by itself for a while
#define NVMTL_RW_BACK_NS  (500ull * 1000 * 1000)
#if NVMTL_RELEASE
#define NVMTL_RW_TELL     5000
#else
#define NVMTL_RW_TELL     50
#endif
#define NVMTL_RW_MAX_NS   (30ull * 1000 * 1000)    // the reader's bound per command buffer
#define NVMTL_RW_SUM_NS   (28ull * 1000 * 1000)    // what one forgiven window and those behind it may add up to
@interface NVMTLCommandBuffer () { @public NSMutableArray *_rwReads; uint64_t _rwLeftAt, _rwAt; uint32_t _rwId, _rwAsked; BOOL _rwLeaves, _rwPage; } - (void)nvmtlWaitExecuted; @end
@interface NVMTLTexture () { @public uint32_t _rwSeen; int8_t _rwLayer; } @end
static _Atomic unsigned gRwOut, gRwLeft, gRwPieceUs, gRwLayerUs;   // <wtl/> gRwLayerUs: the same of an app's window
static _Atomic uint64_t gRwLayerAt; static _Atomic uint64_t gRwLateUntil, gRwLandAt;   // <wtl/> gRwPieceUs: GPU time of a piece of a page, on average
static uint64_t nvmtl_rw_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int nvmtl_rw_ws(void) { static int ws = -1; if (ws < 0) ws = getprogname() && !strcmp(getprogname(), "WindowServer"); return ws; }
static int nvmtl_rw_key(void) {
    static int env = -2; if (env == -2) { const char *e = getenv("NVMTL_READER_WAITS"); env = nvmtl_vk_vendor() != 0x8086 ? 0 : e && *e >= '0' && *e <= '3' ? *e - '0' : -1; }
    return env >= 0 ? env : nvmtl_xe_on();
}
static int nvmtl_rw_token(void) { static int tok = -1; static dispatch_once_t once; dispatch_once(&once, ^{ int t; if (notify_register_check(NVMTL_RW_NOTE, &t) == NOTIFY_STATUS_OK) tok = t; }); return tok; }

static int nvmtl_rw_late_token(void) { static int tok = -1; static dispatch_once_t once; dispatch_once(&once, ^{ int t; if (notify_register_check(NVMTL_RW_NOTE_LATE, &t) == NOTIFY_STATUS_OK) tok = t; }); return tok; }

// The compositor's side.
static uint64_t nvmtl_rw_frame_us(void) {   // one frame of the fastest display that runs, as IOFramebuffer publishes it; 0 unknown
    io_iterator_t it = 0; io_service_t o; uint64_t best = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOFramebuffer"), &it) != KERN_SUCCESS) return 0;
    while ((o = IOIteratorNext(it))) {
        uint64_t v[2] = {0, 0}; CFStringRef k[2] = {CFSTR("IOFBCurrentPixelCount"), CFSTR("IOFBCurrentPixelClock")};
        for (int i = 0; i < 2; i++) {
            CFTypeRef n = IORegistryEntryCreateCFProperty(o, k[i], kCFAllocatorDefault, 0);
            if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue(n, kCFNumberSInt64Type, &v[i]);
            if (n) CFRelease(n);
        }
        IOObjectRelease(o);
        const uint64_t us = v[1] > 1000000 && v[0] < (1ull << 32) ? v[0] * 1000000 / v[1] : 0;
        if (us >= 2000 && us <= 50000 && (!best || us < best)) best = us;
    }
    IOObjectRelease(it);
    return best;
}
static void nvmtl_rw_say_late(void) {   // every two seconds at most, off the compositor's thread
    static _Atomic unsigned n; static _Atomic uint64_t was;
    const BOOL on = nvmtl_xe_on();
    if (atomic_fetch_add(&n, 1) % 4 || (!on && !atomic_load(&was))) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        const uint64_t f = on ? nvmtl_rw_frame_us() : 0, us = f ? MIN(MAX(f * 3 / 4, 6000), 16000) : 0;
        const int t = nvmtl_rw_late_token();
        if (t < 0 || atomic_exchange(&was, us) == us) return;
        notify_set_state(t, us); nvlog("reader-waits: a window may take %llu us (a frame is %llu)", (unsigned long long)us, (unsigned long long)f);
    });
}
static _Atomic uint64_t gRwSaid;   // when it last told the apps that it waits
static BOOL nvmtl_rw_reader(void) {
    if (!nvmtl_rw_ws()) return NO;
    if (nvmtl_rw_key()) return YES;
    const uint64_t said = atomic_load(&gRwSaid); return said && nvmtl_rw_now() - said < NVMTL_RW_HOLD_NS;
}
static void nvmtl_rw_say(void) {   // at each commit; the notify call itself at most twice a second
    if (!nvmtl_rw_key()) return;
    const uint64_t now = nvmtl_rw_now(); uint64_t said = atomic_load(&gRwSaid);
    if (said && now - said < 500000000ull) return;
    if (!atomic_compare_exchange_strong(&gRwSaid, &said, now)) return;
    const int t = nvmtl_rw_token(); if (t >= 0) notify_set_state(t, now);
    nvmtl_rw_say_late(); nvmtl_pt_say();   // xg_pagetile.h
    if (!said) nvlog("reader-waits: this process waits for the windows it reads (state %s)", t >= 0 ? "published" : "NOT published");
}
static NVMTLCommandBuffer *nvmtl_rw_other_queue(NVMTLCommandBuffer *cb, NVMTLTexture *r);   // NVMTLEventSync.m: this process writes r on another queue
// A surface cb reads: kept for its commit when its writer has not finished. Once per surface and command buffer.
static void nvmtl_rw_note(NVMTLCommandBuffer *cb, NVMTLTexture *r) {
    static _Atomic uint32_t ids;
    if (!cb || !r->_surf || !r->_hostImg) return;
    const BOOL reader = nvmtl_rw_reader();
    if (!reader && (!atomic_load_explicit(&gRwOut, memory_order_relaxed) || !nvmtl_rw_other_queue(cb, r))) return;
    if (!cb->_rwId) { do cb->_rwId = atomic_fetch_add(&ids, 1) + 1; while (!cb->_rwId); }
    if (r->_rwSeen == cb->_rwId) return;
    r->_rwSeen = cb->_rwId;
    nvmtl_busy_tag t;
    if (!nvmtl_busy_read(r->_surf, r->_plane, &t) || t.done || t.pad != NVMTL_BUSY_THIS_GPU || (reader && t.pid == getpid())) return;
    if (!cb->_rwReads) cb->_rwReads = [NSMutableArray new];
    [cb->_rwReads addObject:r];
}
static void nvmtl_rw_wait(NVMTLCommandBuffer *cb) {   // before the submit, outside every lock
    if (nvmtl_rw_ws()) nvmtl_rw_say();
    if (!cb->_rwReads.count) return;
    static _Atomic unsigned held, late; static _Atomic uint64_t total; static _Atomic unsigned worst;
    const uint64_t t0 = nvmtl_rw_now(); BOOL waited = NO, given = NO;
    for (NVMTLTexture *r in cb->_rwReads) for (;;) {
        nvmtl_busy_tag t;
        if (!nvmtl_busy_read(r->_surf, r->_plane, &t) || t.done) break;
        const uint64_t raw = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
        if (t.stamp_ns <= raw && raw - t.stamp_ns > NVMTL_BUSY_STALE_NS) break;   // its app is gone
        if (nvmtl_rw_now() - t0 > NVMTL_RW_MAX_NS) { given = YES; break; }
        waited = YES; usleep(50);
    }
    cb->_rwReads = nil;
    if (!waited) return;
    const unsigned us = (unsigned)((nvmtl_rw_now() - t0) / 1000), n = atomic_fetch_add(&held, 1) + 1; const uint64_t sum = atomic_fetch_add(&total, us) + us;
    if (us > atomic_load(&worst)) atomic_store(&worst, us);
    const unsigned g = given ? atomic_fetch_add(&late, 1) + 1 : atomic_load(&late);
    if (n <= 3 || n % 2000 == 0 || (given && g <= 5)) nvlog("reader-waits: %u commits waited for a window, %llu us on average, %u at most, %u gave up", n, (unsigned long long)(sum / n), atomic_load(&worst), g);
}

// The app's side.
static _Atomic uint64_t gRwLateNs;   // the limit the compositor gave; 0 the fixed one
// How many layers may be on their way: so many that, each at the limit, they stay under NVMTL_RW_SUM_NS. 0 is the fixed limit.
static unsigned nvmtl_rw_most(uint64_t limit) { return limit * 2 > NVMTL_RW_SUM_NS ? 1 : limit > 7000000 ? 2 : 3; }
// Whether the app must wait by itself for a while, from how long each layer took. One late layer adds 3, one in time takes 1 away.
static int nvmtl_rw_slow(int *score, uint64_t took, uint64_t limit) {
    if (took <= limit) { if (*score > 0) --*score; return 0; }
    *score += 3;
    const uint64_t rest = (nvmtl_rw_most(limit) - 1) * limit, room = NVMTL_RW_SUM_NS > rest ? NVMTL_RW_SUM_NS - rest : 0;
    if (took <= (limit * 2 < room ? limit * 2 : room) && *score < 12) return 0;
    *score = 0; return 1;
}
static BOOL nvmtl_rw_told(void) {   // does the compositor wait? Asked four times a second at most.
    static _Atomic uint64_t asked, state; const uint64_t now = nvmtl_rw_now(); uint64_t at = atomic_load(&asked);
    if ((!at || now - at > 250000000ull) && atomic_compare_exchange_strong(&asked, &at, now)) {
        uint64_t s = 0; const int t = nvmtl_rw_token(); if (t < 0 || notify_get_state(t, &s) != NOTIFY_STATUS_OK) s = 0;
        atomic_store(&state, s);
        static int64_t env = -2; if (env == -2) { const char *e = getenv("NVMTL_READER_LATE"); env = e && *e >= '0' && *e <= '9' ? strtoll(e, NULL, 10) : -1; }
        uint64_t l = 0; const int tl = env < 0 ? nvmtl_rw_late_token() : -1;
        if (env >= 0) l = (uint64_t)env; else if (tl < 0 || notify_get_state(tl, &l) != NOTIFY_STATUS_OK) l = 0;
        atomic_store(&gRwLateNs, l >= 1000 && l <= 50000 ? l * 1000 : 0);
    }
    const uint64_t s = atomic_load(&state); return s && (s > now || now - s < NVMTL_RW_FRESH_NS);
}
static BOOL nvmtl_rw_webkit(void) { static int on = -1; if (on < 0) { const char *p = getprogname(); on = p && (!strcmp(p, "com.apple.WebKit.GPU") || getenv("NVMTL_PAGE_LAYERS")); } return on; }
static BOOL nvmtl_rw_pages(void) {
    static int env = -2; if (env == -2) { const char *e = getenv("NVMTL_PAGE_LAYERS"); env = e && (*e == '0' || *e == '1') ? *e - '0' : -1; }
    return env >= 0 ? env : (nvmtl_xe_opt() & 2147483648u) == 0;
}
#include "xg_fullscreen.h"
// Chromium and every Electron app. Their GPU process draws each piece of a page into a surface of its own and gives it to a CALayer; every
// piece was waited for here (190 a second at 4K, 85 % of the thread's time). The same rules as Safari's pages, with these differences:
//  - the surfaces have no name to go by. What says that one is for the compositor is the process itself: it has been a layer's contents. A
//    surface's first drawing, before that, is waited for; so is one that never goes to a layer (a capture, a video being encoded), which somebody may read with the CPU.
//    A page whose width changes gets new surfaces all the time, though, and nine first drawings waited for one by one stopped it for 50 ms: one that is
//    as high as a piece shown a moment ago, in the same format and in whole steps of 32 points as Chromium cuts them, is let go the first time.
//    It is asked once per surface; drawn again without having been shown, it is waited for.
//  - Chromium itself waits, before it shows a frame, until the GPU has done the one before: what the compositor may have to wait for is one frame's
//    pieces, not a queue without end. So the GPU time on its way may be twice the limit (NVMTL_RW_PAGE_NS at most, under the compositor's own bound),
//    not one limit: a 4K page of nine pieces of 1.7 ms waited in the middle of every frame, 38 frames a second with the GPU idle 40 % of the time.
//  - a late piece halves that for half a second, a second one leaves one on its way at most; it does not go back to waiting for each of its own.
// NVMTL_CHROMIUM_LAYERS=0 for one process; the switch for Safari's pages turns this off too.
static BOOL nvmtl_rw_chromium(void) {
    static int on = -1;
    if (on < 0) { int is = 0; for (int i = 1; i < *_NSGetArgc() && !is; i++) is = !strcmp((*_NSGetArgv())[i], "--type=gpu-process");
        const char *v = getenv("NVMTL_CHROMIUM_LAYERS"); on = is && !(v && *v == '0'); }
    return on;
}
static const void *const nvmtl_rw_shown_key = &nvmtl_rw_shown_key;
static IMP gRwSetContents;
static struct { uint32_t h, fmt; uint64_t at; } gRwCut[8]; static os_unfair_lock gRwCutLock = OS_UNFAIR_LOCK_INIT;   // how high the pieces shown lately were
static BOOL nvmtl_rw_cut(IOSurfaceRef s, BOOL shown) {
    const uint32_t w = (uint32_t)IOSurfaceGetWidth(s), h = (uint32_t)IOSurfaceGetHeight(s), f = IOSurfaceGetPixelFormat(s); if (!w || !h || (w | h) & 31 || w < 256 || IOSurfaceGetPlaneCount(s)) return NO;
    const uint64_t now = nvmtl_rw_now(); BOOL y = NO; int old = 0; os_unfair_lock_lock(&gRwCutLock);
    for (int i = 0; i < 8 && !y; i++) { if (gRwCut[i].h == h && gRwCut[i].fmt == f && now - gRwCut[i].at < 2000000000ull) { y = YES; old = i; } else if (gRwCut[i].at < gRwCut[old].at) old = i; }
    if (shown) { gRwCut[old].h = h; gRwCut[old].fmt = f; gRwCut[old].at = now; }
    os_unfair_lock_unlock(&gRwCutLock); return y;
}
static const void *const nvmtl_rw_first_key = &nvmtl_rw_first_key;
static BOOL nvmtl_rw_first(IOSurfaceRef s) {   // may its first drawing go on? NVMTL_FIRST_PIECE=0 for one process: never
    static int on = -1; if (on < 0) { const char *v = getenv("NVMTL_FIRST_PIECE"); on = !(v && *v == '0'); }
    if (!on || objc_getAssociatedObject((__bridge id)s, nvmtl_rw_first_key)) return NO;
    objc_setAssociatedObject((__bridge id)s, nvmtl_rw_first_key, @YES, OBJC_ASSOCIATION_RETAIN); return nvmtl_rw_cut(s, NO);
}
static void nvmtl_rw_set_contents(id layer, SEL sel, id what) {
    if (what && CFGetTypeID((__bridge CFTypeRef)what) == IOSurfaceGetTypeID()) nvmtl_rw_cut((__bridge IOSurfaceRef)what, YES);
    if (what && CFGetTypeID((__bridge CFTypeRef)what) == IOSurfaceGetTypeID() && !objc_getAssociatedObject(what, nvmtl_rw_shown_key)) objc_setAssociatedObject(what, nvmtl_rw_shown_key, @YES, OBJC_ASSOCIATION_RETAIN);
    nvmtl_op_layer(layer, what);   // xg_opaque.h
    nvmtl_fs_wanted(layer);   // xg_fullscreen.h
    ((void (*)(id, SEL, id))gRwSetContents)(layer, sel, what);
    nvmtl_fs_given(layer);
}
static void nvmtl_rw_hook_contents(void) {
    static dispatch_once_t once; dispatch_once(&once, ^{
        Method m = class_getInstanceMethod(objc_getClass("CALayer"), sel_registerName("setContents:"));
        if (m) { gRwSetContents = method_getImplementation(m); method_setImplementation(m, (IMP)nvmtl_rw_set_contents); } });
}
static BOOL nvmtl_rw_shown(IOSurfaceRef s) {   // has this process given it to a layer?
    nvmtl_rw_hook_contents();
    return objc_getAssociatedObject((__bridge id)s, nvmtl_rw_shown_key) != nil;
}
static BOOL nvmtl_rw_layer(NVMTLTexture *r) {
    if (!r->_surf || !r->_hostImg) return NO;
    if (nvmtl_rw_chromium() && r->_rwLayer != 3) {   // asked again until it has been shown
        if (IOSurfaceGetPlaneCount(r->_surf)) return NO;
        if (!nvmtl_rw_shown(r->_surf)) { if (!nvmtl_rw_first(r->_surf)) return NO; r->_rwLayer = 4; return YES; }
        r->_rwLayer = 3; return YES;
    }
    if (!r->_rwLayer) { CFTypeRef n = IOSurfaceCopyValue(r->_surf, kIOSurfaceName); const BOOL s = n && CFGetTypeID(n) == CFStringGetTypeID();
        r->_rwLayer = s && CFEqual(n, CFSTR("CA Whippet Drawable")) ? 1 : s && nvmtl_rw_webkit() && CFEqual(n, CFSTR("WebKit LayerBacking")) ? 3 : 2; if (n) CFRelease(n); }
    return r->_rwLayer == 1 || (r->_rwLayer == 3 && nvmtl_rw_pages());
}
// How many pieces of a page may be on their way: as many as the GPU should finish within the limit, by what one took on average. At least
// one, and eight at most.
static unsigned nvmtl_rw_room(uint64_t limit, unsigned piece_us) {
    const uint64_t l = (limit ? limit : NVMTL_RW_LATE_NS) / 1000, n = piece_us ? l / piece_us : 2;
    return n < 1 ? 1 : n > 8 ? 8 : (unsigned)n;
}
#define NVMTL_RW_PAGE_NS (24ull * 1000 * 1000)
#define NVMTL_RW_COLD_NS (100ull * 1000 * 1000)   // nothing drawn for so long: the GPU has gone to a low clock, and what a piece takes is not known
#define NVMTL_RW_COLD_US 12000
static _Atomic int gRwTight; static _Atomic uint64_t gRwTightAt;   // 0 the whole time, 1 half of it, 2 one piece
static uint64_t nvmtl_rw_page_time(uint64_t limit) { const uint64_t l = 2 * (limit ? limit : NVMTL_RW_LATE_NS); return l < NVMTL_RW_PAGE_NS ? l : NVMTL_RW_PAGE_NS; }
static int nvmtl_rw_tight(uint64_t now) {   // one step looser after each half second without a late one
    int k = atomic_load(&gRwTight); uint64_t at = atomic_load(&gRwTightAt);
    if (k > 0 && now > at && now - at > NVMTL_RW_BACK_NS && atomic_compare_exchange_strong(&gRwTightAt, &at, now)) atomic_store(&gRwTight, --k);
    return k;
}
static unsigned nvmtl_rw_page_room(uint64_t limit, unsigned piece_us, int tight) {
    if (tight >= 2) return 1;
    const uint64_t n = nvmtl_rw_page_time(limit) / (tight ? 2000 : 1000) / (piece_us ? piece_us : NVMTL_RW_COLD_US);
    return n < 1 ? 1 : n > 16 ? 16 : (unsigned)n;
}
static void nvmtl_rw_page_took(uint64_t now, uint64_t took, uint64_t limit) {
    if (took <= nvmtl_rw_page_time(limit) + (NVMTL_RW_SUM_NS - NVMTL_RW_PAGE_NS)) return;   // the compositor's own frame is drawn in between: 7 ms at 4K
    const int k = atomic_load(&gRwTight); uint64_t at = atomic_load(&gRwTightAt); if (k && now > at && now - at < 50000000ull) { atomic_store(&gRwTightAt, now); return; }   // the same lateness, seen by the pieces behind it
    atomic_store(&gRwTight, k < 2 ? k + 1 : 2); atomic_store(&gRwTightAt, now);
}
// Chromium's pieces on their way, oldest first. A new one waits until fewer than most are.
static NSMutableArray *gRwLine; static NSObject *nvmtl_rw_line_lock(void) { static NSObject *l; static dispatch_once_t o; dispatch_once(&o, ^{ l = [NSObject new]; gRwLine = [NSMutableArray new]; }); return l; }
static void nvmtl_rw_line_room(unsigned most) {
    for (;;) {
        NVMTLCommandBuffer *old = nil;
        @synchronized (nvmtl_rw_line_lock()) { if (gRwLine.count >= most) { old = gRwLine[0]; [gRwLine removeObjectAtIndex:0]; } }
        if (!old) return;
        [old nvmtlWaitExecuted];
    }
}
static BOOL nvmtl_busy_marks_on(void);   // NVMTLEventSync.m
// <wtl> An app's windows go by the same line. A window that changes size is two layers or more a frame, of 2 to 4 ms each at 3840x2160: counted by their number, two at
// most, the second frame was waited for in nearly every step, and one late layer made the app wait for each of its own for half a second, longer than the whole
// animation: 45 steps a second and not 60. So the GPU time on its way is bounded, by the limit itself and not twice, for no one else holds an app back.
static unsigned nvmtl_rw_window_room(uint64_t limit, unsigned layer_us, int tight) { return nvmtl_rw_page_room((limit ? limit : NVMTL_RW_LATE_NS) / 2, layer_us, tight); }
// </wtl>
static BOOL nvmtl_rw_leave(NVMTLCommandBuffer *cb) {   // at commit, before the last part is sealed
    const int key = nvmtl_rw_ws() ? 0 : nvmtl_rw_key();
    if (!key || !nvmtl_busy_marks_on() || cb->_parts.count || !cb->_surfDirty.count || cb->_presentations.count || cb->_present || cb->_scheduleAfterPublish) return NO;
    BOOL page = NO;   // <wtl/>
    for (NVMTLTexture *t in cb->_surfDirty) { NVMTLTexture *r = t->_parent ? t->_parent : t; if (!nvmtl_rw_layer(r)) return NO; if (r->_rwLayer >= 3) page = YES; }
    cb->_rwPage = page;
    const uint64_t now = cb->_rwAt = nvmtl_rw_now();
    static _Atomic unsigned why[3];   // waited for: the compositor said nothing, a late window, enough on their way
    if (key < 2 && (!page || nvmtl_rw_chromium())) {
        if (!nvmtl_rw_told()) { atomic_fetch_add(&why[0], 1); return NO; }
        const uint64_t last = atomic_load(page ? &gRwLandAt : &gRwLayerAt); _Atomic unsigned *us = page ? &gRwPieceUs : &gRwLayerUs; if (!atomic_load(&gRwOut) && now > last && now - last > NVMTL_RW_COLD_NS) atomic_store(us, 0);
        const int tight = nvmtl_rw_tight(now); if (tight) atomic_fetch_add(&why[1], 1);
        const uint64_t limit = atomic_load(&gRwLateNs);
        nvmtl_rw_line_room(page ? nvmtl_rw_page_room(limit, atomic_load(us), tight) : nvmtl_rw_window_room(limit, atomic_load(us), tight));
        cb->_rwAt = nvmtl_rw_now();
        @synchronized (nvmtl_rw_line_lock()) { [gRwLine addObject:cb]; }
    } else if (key < 2) {
        const int w = !nvmtl_rw_told() ? 0 : now < atomic_load(&gRwLateUntil) ? 1 : atomic_load(&gRwOut) >= nvmtl_rw_room(atomic_load(&gRwLateNs), atomic_load(&gRwPieceUs)) ? 2 : -1;
        if (w >= 0) { atomic_fetch_add(&why[w], 1); return NO; }
    }
    atomic_fetch_add(&gRwOut, 1); cb->_rwLeftAt = now; cb->_rwLeaves = YES;
    const unsigned n = atomic_fetch_add(&gRwLeft, 1) + 1;
    if (page && (n == 1 || n % 2000 == 0)) nvlog_raw("reader-waits: %u pieces of pages handed over without waiting (%u us each); waited for: %u nobody waits, %u after a late one, %u enough on their way", n, atomic_load(&gRwPieceUs), atomic_load(&why[0]), atomic_load(&why[1]), atomic_load(&why[2]));
    else if (n == 1 || n % NVMTL_RW_TELL == 0) nvlog_every("reader-waits: %u window updates handed over without waiting; waited for: %u nobody waits, %u after a late one, %u enough on their way", n, atomic_load(&why[0]), atomic_load(&why[1]), atomic_load(&why[2]));
    return YES;
}
// What a return address on the stack of a "scheduled" wait says: 1 the layer goes to the compositor, or its old drawable is let go;
// 2 CoreAnimation's own drawing worker; 0 nothing. Names are looked up once per address. A macOS where they differ says 0: wait.
static int nvmtl_rw_who(const void *p) {
    static struct { _Atomic(const void *) at; _Atomic int8_t who; } e[256];
    const unsigned h = (uint32_t)((uint32_t)((uintptr_t)p >> 2) * 2654435761u) >> 24;   // 0..255
    if (atomic_load(&e[h].at) == p) { const int w = atomic_load(&e[h].who); if (atomic_load(&e[h].at) == p) return w; }
    Dl_info d; const char *n = dladdr(p, &d) ? d.dli_sname : NULL;
    const int w = !n ? 0 : strstr(n, "CABackingStoreGetFrontTexture") || strstr(n, "13AccelDrawable6detach") || strstr(n, "CABackingStoreUpdate_") ? 1 : !strcmp(n, "start_wqthread") ? 2 : 0;
    atomic_store(&e[h].at, NULL); atomic_store(&e[h].who, (int8_t)w); atomic_store(&e[h].at, p);
    return w;
}
// The first frame on the stack that is not the drawing machinery's: is it WebKit itself? Its flush of a piece it hands over is a tail call,
// so CoreGraphics need not show. WebCore's own readers (pixels, snapshots, video) are another image. An address is looked up once.
static BOOL nvmtl_rw_page_asked(void *const *b, int n) {
    static struct { _Atomic(const void *) at; _Atomic int8_t who; } e[256];
    for (int i = 1; i < n; i++) {
        const unsigned h = (uint32_t)((uint32_t)((uintptr_t)b[i] >> 2) * 2654435761u) >> 24; int w = -1;
        if (atomic_load(&e[h].at) == b[i]) { w = atomic_load(&e[h].who); if (atomic_load(&e[h].at) != b[i]) w = -1; }
        if (w < 0) {
            Dl_info d; const char *f = dladdr(b[i], &d) && d.dli_fname ? strrchr(d.dli_fname, '/') : NULL; f = f ? f + 1 : "";
            w = !strcmp(f, "WebKit") ? 1 : !strcmp(f, "QuartzCore") || !strcmp(f, "libdispatch.dylib") || !strncmp(f, "NVMTLDriver", 11) ? 2 : 0;
            atomic_store(&e[h].at, NULL); atomic_store(&e[h].who, (int8_t)w); atomic_store(&e[h].at, b[i]);
        }
        if (w != 2) return w == 1;
    }
    return NO;
}
// Someone waits for "scheduled" on a command buffer that was let go. CoreAnimation's worker asks once, right after its own commit; it
// asks again on behalf of a caller this stack does not show, which may be a CPU read.
static void nvmtl_rw_asked(NVMTLCommandBuffer *cb) {
    if (!cb->_rwLeftAt) return;
    const BOOL first = cb->_rwAsked++ == 0;
    if (nvmtl_rw_key() == 3) return;
    void *b[40]; const int n = backtrace(b, 40);
    if (cb->_rwPage) { if (first && (nvmtl_rw_chromium() || nvmtl_rw_page_asked(b, n))) return; }   // <wtl/>
    else for (int i = 1; i < n; i++) { const int w = nvmtl_rw_who(b[i]); if (w == 1 || (w == 2 && first)) return; }
    static _Atomic unsigned reads; const unsigned k = atomic_fetch_add(&reads, 1) + 1;
    if (k <= 2 || k % 5000 == 0) nvlog("reader-waits: %u times the GPU was waited for, a window may be read by the CPU", k);
    [cb waitUntilCompleted];
}
static void nvmtl_rw_landed(NVMTLCommandBuffer *cb, double gpu) {   // gpu: seconds it ran there, 0 not known
    if (!cb->_rwAt) return;   // not a layer's
    const uint64_t now = nvmtl_rw_now();
    static _Atomic int score;   // two finishing at once may lose one count
    const uint64_t took = now - cb->_rwAt, limit = atomic_load(&gRwLateNs); int k = atomic_load(&score);
    const BOOL line = !cb->_rwPage || nvmtl_rw_chromium();   // <wtl/>
    if (line) nvmtl_rw_page_took(now, took, limit);   // <wtl/>
    else if (limit ? nvmtl_rw_slow(&k, took, limit) : took > NVMTL_RW_LATE_NS) atomic_store(&gRwLateUntil, now + NVMTL_RW_BACK_NS);
    atomic_store(&score, k);
    if (cb->_rwPage) {   // <wtl> the GPU's own time for it: since it was committed, or since the one before it was done
        const uint64_t was = atomic_exchange(&gRwLandAt, now), from = was > cb->_rwAt ? was : cb->_rwAt; const unsigned us = (unsigned)MIN((now > from ? now - from : 0) / 1000, 100000), a = atomic_load(&gRwPieceUs);
        atomic_store(&gRwPieceUs, MAX(1u, a ? (a * 7 + us) / 8 : us));
    } else {
        const uint64_t was = atomic_exchange(&gRwLayerAt, now), from = was > cb->_rwAt ? was : cb->_rwAt; const unsigned us = (unsigned)MIN(gpu > 0 ? (uint64_t)(gpu * 1e6) : (now > from ? now - from : 0) / 1000, 100000), a = atomic_load(&gRwLayerUs);   // by the GPU's clock: the compositor's own frames run in between
        atomic_store(&gRwLayerUs, MAX(1u, a ? (a * 7 + us) / 8 : us));
    }   // </wtl>
    cb->_rwAt = 0;
    if (cb->_rwLeftAt) { cb->_rwLeftAt = 0; atomic_fetch_sub(&gRwOut, 1); if (line) @synchronized (nvmtl_rw_line_lock()) { [gRwLine removeObjectIdenticalTo:cb]; } }
}
#endif
