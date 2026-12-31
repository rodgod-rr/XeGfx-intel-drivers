// <wtl> Going in and out of full screen with the right size: Chrome, Electron and WebKit.
//
// AppKit animates between two still pictures of the window, before and after, and takes the second as soon as the window has its new size. These
// programs draw the page in another process, so the picture often still has the old page, and it stays until the animation ends (0.5 s).
//  - Chromium turns its own wait off for full screen (ShouldWaitInPreCommit, crbug 875707): wrong nearly always, once a page takes over ~16 ms.
//  - WebKit has AppKit hold the picture (_holdResizeSnapshotWithReason:) and lets go when it has the new page, but the page reaches WindowServer
//    with the next CoreAnimation commit, 9 to 30 ms later: 11 of 40 wrong with a page that takes 0.3 s to lay out.
//  - meanwhile AppKit says the window is covered, and a page that hears it before its new size stops drawing until the end.
// This driver is loaded in the process that has the window too. There, from "will" to 0.5 s after "did" of a full screen change:
//  - the window is not reported as covered;
//  - WebKit's hold lasts until 34 ms after it lets go;
//  - for Chromium the picture is held until its GPU process has handed over a frame of the new size drawn anew, plus 34 ms; 500 ms at most, what
//    Chromium itself waits outside full screen.
// The two processes talk by notify(3): <..>.want.<pid> has the size, <..>.frame.<pid> says it is there. Outside a change nothing is walked.
// 67108864 in xe-live's second number turns it off; NVMTL_FULLSCREEN_PICTURE=0 for one process.
#include <crt_externs.h>
#include <pthread.h>
#define NVMTL_FS_WANT  "org.xegfx.fullscreen.want.%d"
#define NVMTL_FS_FRAME "org.xegfx.fullscreen.frame.%d"
#define NVMTL_FS_AFTER_MS 34
#define NVMTL_FS_WEAK_MS 200
#define NVMTL_FS_MOST_MS  500
static BOOL nvmtl_fs_on(void) {
    static int env = -2; if (env == -2) { const char *e = getenv("NVMTL_FULLSCREEN_PICTURE"); env = e && (*e == '0' || *e == '1') ? *e - '0' : -1; }
    return env >= 0 ? env : nvmtl_xe_on() && !(nvmtl_xe_opt() & 67108864u);
}
static int nvmtl_fs_note(const char *f, int pid) { char n[80]; int t = -1; snprintf(n, sizeof n, f, pid); return notify_register_check(n, &t) == NOTIFY_STATUS_OK ? t : -1; }
static void nvmtl_fs_after(int ms, dispatch_block_t b) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ms * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), b); }

// ---- Chromium's GPU process: called before and after each -[CALayer setContents:], on its main thread
@protocol nvmtl_fs_transaction + (void)flush; + (BOOL)addCommitHandler:(void (^)(void))b forPhase:(unsigned)p; @end
#define NVMTL_FS_CA ((Class<nvmtl_fs_transaction>)objc_getClass("CATransaction"))   // QuartzCore is not linked
static struct { int want, frame; uint64_t size, until; BOOL pending; CFMutableSetRef old; Class plain; NSHashTable<CALayer *> *__strong roots; } gFs = { -1, -1 };
static CALayer *nvmtl_fs_root(CALayer *l) { while (l.superlayer) l = l.superlayer; return l; }
static void nvmtl_fs_collect(CALayer *l) { id c = l.contents; if (c) CFSetAddValue(gFs.old, (__bridge void *)c); for (CALayer *s in l.sublayers) nvmtl_fs_collect(s); }
struct nvmtl_fs_sum { double w, h, fresh, old, right; };
static void nvmtl_fs_add(CALayer *l, CALayer *root, struct nvmtl_fs_sum *z) {
    id c = l.contents;
    if (c || (!l.sublayers.count && object_getClass(l) != gFs.plain)) {   // or a video: a layer of another class
        const CGRect r = [l convertRect:l.bounds toLayer:root]; const double x = r.origin.x + r.size.width, y = r.origin.y + r.size.height; z->w = MAX(z->w, x); z->h = MAX(z->h, y);
        if (c && CFGetTypeID((__bridge CFTypeRef)c) == IOSurfaceGetTypeID() && IOSurfaceGetWidth((__bridge IOSurfaceRef)c) > 64) {   // smaller ones are plain colours
            const double a = r.size.width * r.size.height;
            if (CFSetContainsValue(gFs.old, (__bridge void *)c)) z->old += a; else { z->fresh += a; z->right = MAX(z->right, x); }
        }
    }
    for (CALayer *s in l.sublayers) nvmtl_fs_add(s, root, z);
}
static void nvmtl_fs_forget(void) { gFs.size = 0; if (gFs.old) CFSetRemoveAllValues(gFs.old); }
static void nvmtl_fs_wanted(CALayer *l) {   // before the layer gets its new contents
    if (gFs.want < 0 || !pthread_main_np()) return;
    if (l.superlayer) {   // a new layer is given its contents before it is put in the window: the windows are remembered
        CALayer *root = nvmtl_fs_root(l); static __unsafe_unretained CALayer *last;   // only compared
        if (root != last || ![gFs.roots containsObject:root]) { if (!gFs.roots) gFs.roots = [NSHashTable weakObjectsHashTable]; [gFs.roots addObject:root]; last = root; }
    }
    int news = 0; if (notify_check(gFs.want, &news) != NOTIFY_STATUS_OK || !news) return;
    uint64_t s = 0; if (notify_get_state(gFs.want, &s) != NOTIFY_STATUS_OK || !s) return;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (now > gFs.until) { 
        if (!gFs.old) gFs.old = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);   // kept alive: a new surface must not get the address of an old one
        CFSetRemoveAllValues(gFs.old); for (CALayer *root in gFs.roots) nvmtl_fs_collect(root);
        nvmtl_fs_after(NVMTL_FS_MOST_MS + 200, ^{ if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) > gFs.until) nvmtl_fs_forget(); });
    }
    gFs.size = s; gFs.until = now + (NVMTL_FS_MOST_MS + 100) * 1000000ull;
}
static void nvmtl_fs_given(CALayer *l) {
    if (!gFs.size || gFs.pending || !pthread_main_np()) return;
    if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) > gFs.until) { nvmtl_fs_forget(); return; }
    gFs.pending = YES;
    [NVMTL_FS_CA addCommitHandler:^{   // once WindowServer has it
        gFs.pending = NO; if (!gFs.size) return;
        CALayer *root = nvmtl_fs_root(l); struct nvmtl_fs_sum z = { 0 }; nvmtl_fs_add(root, root, &z);
        // 2: drawn anew, for the most part, up to the right edge (a page is given an in-between size first, and only the last one reaches it).
        // 1: nothing old, but not known to be the last: that, or a video alone.
        if (fabs(z.w - (double)(gFs.size >> 32)) > 1.5 || fabs(z.h - (double)(uint32_t)gFs.size) > 1.5 || z.fresh < z.old) return;
        notify_set_state(gFs.frame, z.fresh > z.old && z.right >= z.w - 2 ? 2 : 1); char n[80]; snprintf(n, sizeof n, NVMTL_FS_FRAME, getppid()); notify_post(n);
    } forPhase:2];
}
static void nvmtl_fs_gpu_start(void) {
    gFs.plain = objc_getClass("CALayer"); gFs.want = nvmtl_fs_note(NVMTL_FS_WANT, getppid()); int n; if (gFs.want >= 0) notify_check(gFs.want, &n); gFs.frame = nvmtl_fs_note(NVMTL_FS_FRAME, getppid());
    if (gFs.frame >= 0) notify_set_state(gFs.frame, 3);   // "I am here": without it the other side does not hold
}

// ---- the process that has the window
@interface NSObject (nvmtl_fs) - (NSInteger)windowNumber; - (id)windowWithWindowNumber:(NSInteger)n; + (id)sharedApplication; - (NSUInteger)occlusionState; - (id)contentView; - (CGRect)bounds; - (id)_holdResizeSnapshotWithReason:(NSString *)r; @end
static NSString *const nvmtl_fs_reason = @"waiting for the page";
static NSMutableDictionary<NSNumber *, NSNumber *> *gFsWindows;   // window number: which change. Main thread
static IMP gFsOcclusion, gFsHold; static dispatch_block_t gFsLet; static uint64_t gFsSince, gFsTurn, gFsWeak; static NSInteger gFsHeld; static int gFsWant = -1, gFsFrame = -1;
static NSUInteger nvmtl_fs_occlusion(id w, SEL sel) {
    const NSUInteger s = ((NSUInteger (*)(id, SEL))gFsOcclusion)(w, sel);
    return pthread_main_np() && gFsWindows.count && gFsWindows[@([w windowNumber])] ? s | 2 /* NSWindowOcclusionStateVisible */ : s;
}
static id nvmtl_fs_hold(id w, SEL sel, NSString *why) {
    dispatch_block_t let = ((id (*)(id, SEL, id))gFsHold)(w, sel, why);
    if (!let || why == nvmtl_fs_reason || !nvmtl_fs_on()) return let;
    return [^{ [NVMTL_FS_CA flush]; nvmtl_fs_after(NVMTL_FS_AFTER_MS, let); } copy];
}
static void nvmtl_fs_let(const char *why) {
    dispatch_block_t b = gFsLet; gFsLet = nil; if (!b) return;
    nvlog("full screen: picture held %llu ms (%s)", (unsigned long long)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - gFsSince) / 1000000, why); b();
}
static void nvmtl_fs_over(NSNumber *k, NSNumber *change) {   // AppKit decides about this window again
    if (![gFsWindows[k] isEqual:change]) return;
    [gFsWindows removeObjectForKey:k]; id w = [[objc_getClass("NSApplication") sharedApplication] windowWithWindowNumber:k.integerValue];
    if (w && !([w occlusionState] & 2)) [NSNotificationCenter.defaultCenter postNotificationName:@"NSWindowDidChangeOcclusionStateNotification" object:w];
}
static BOOL nvmtl_fs_chromium(void) { static int on = -1; if (on < 0) on = objc_getClass("NativeWidgetMacNSWindow") != Nil; return on; }
static BOOL nvmtl_fs_ready(id w) {   // at the first change of a program that draws its page elsewhere
    static int ok = -1; if (ok >= 0) return ok;
    if (!nvmtl_fs_chromium() && !objc_getClass("WKWebView")) return NO;   // WebKit may still come
    Class c = objc_getClass("NSWindow"); Method o = class_getInstanceMethod(c, sel_registerName("occlusionState")), h = class_getInstanceMethod(c, sel_registerName("_holdResizeSnapshotWithReason:"));
    if (!o || !h) { nvlog("full screen: this AppKit has no way to hold the picture"); return ok = NO; }
    gFsOcclusion = method_getImplementation(o); gFsHold = method_getImplementation(h); method_setImplementation(o, (IMP)nvmtl_fs_occlusion); method_setImplementation(h, (IMP)nvmtl_fs_hold);
    if (nvmtl_fs_chromium()) {
        char n[80]; snprintf(n, sizeof n, NVMTL_FS_FRAME, getpid()); gFsWant = nvmtl_fs_note(NVMTL_FS_WANT, getpid());
        notify_register_dispatch(n, &gFsFrame, dispatch_get_main_queue(), ^(int k) {
            if (!gFsLet) return;
            uint64_t s = 0; notify_get_state(k, &s); const uint64_t turn = gFsTurn;
            if (s != 2) { if (gFsWeak == turn) return; gFsWeak = turn; }   // from the first of these
            nvmtl_fs_after(s == 2 ? NVMTL_FS_AFTER_MS : NVMTL_FS_WEAK_MS, ^{ if (gFsTurn == turn) nvmtl_fs_let(s == 2 ? "the new page" : "nothing old"); });
        });
    }
    nvlog("full screen: the picture waits for the page (%s)", nvmtl_fs_chromium() ? "Chromium" : "WebKit");
    return ok = YES;
}
static void nvmtl_fs_resized(id w) {
    if (!nvmtl_fs_chromium() || gFsWant < 0 || !gFsWindows[@([w windowNumber])] || (gFsLet && gFsHeld != [w windowNumber])) return;
    const CGSize z = [[w contentView] bounds].size; if (z.width < 1 || z.height < 1) return;
    if (!gFsLet) {
        uint64_t here = 0; if (gFsFrame < 0 || notify_get_state(gFsFrame, &here) != NOTIFY_STATUS_OK || !here) return;   // its GPU process is not ours
        gFsLet = [w _holdResizeSnapshotWithReason:nvmtl_fs_reason]; if (!gFsLet) return;
        gFsHeld = [w windowNumber]; gFsSince = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        const uint64_t turn = ++gFsTurn; nvmtl_fs_after(NVMTL_FS_MOST_MS, ^{ if (gFsTurn == turn) nvmtl_fs_let("long enough"); });
    }
    notify_set_state(gFsWant, (uint64_t)lround(z.width) << 32 | (uint32_t)lround(z.height)); char n[80]; snprintf(n, sizeof n, NVMTL_FS_WANT, getpid()); notify_post(n);
}
static void nvmtl_fs_app_start(void) {
    if (!objc_getClass("NSWindow")) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSNotificationCenter *c = NSNotificationCenter.defaultCenter; gFsWindows = [NSMutableDictionary new]; static uint64_t changes;
        for (NSString *n in @[ @"NSWindowWillEnterFullScreenNotification", @"NSWindowWillExitFullScreenNotification" ])
            [c addObserverForName:n object:nil queue:nil usingBlock:^(NSNotification *x) {
                if (!nvmtl_fs_on() || !nvmtl_fs_ready(x.object)) return;
                NSNumber *k = @([x.object windowNumber]), *change = @(++changes); gFsWindows[k] = change;
                nvmtl_fs_after(5000, ^{ nvmtl_fs_over(k, change); });   // a change that failed says no "did"
            }];
        for (NSString *n in @[ @"NSWindowDidEnterFullScreenNotification", @"NSWindowDidExitFullScreenNotification" ])
            [c addObserverForName:n object:nil queue:nil usingBlock:^(NSNotification *x) {
                NSNumber *k = @([x.object windowNumber]), *change = gFsWindows[k]; if (!change) return;
                if (gFsHeld == k.integerValue) nvmtl_fs_let("it is over");
                nvmtl_fs_after(500, ^{ nvmtl_fs_over(k, change); });   // it says "covered" for ~40 ms more
            }];
        [c addObserverForName:@"NSWindowDidResizeNotification" object:nil queue:nil usingBlock:^(NSNotification *x) { if (gFsWindows.count) nvmtl_fs_resized(x.object); }];
    });
}
static void nvmtl_rw_hook_contents(void);
#include "xg_pitch.h"
__attribute__((constructor)) static void nvmtl_fs_start(void) {
    if (nvmtl_rw_ws()) return;
    if (nvmtl_rw_webkit()) nvmtl_pitch_start();
    for (int i = 1; i < *_NSGetArgc(); i++) {
        const char *a = (*_NSGetArgv())[i]; if (strncmp(a, "--type=", 7)) continue;   // one of Chromium's helpers: no window
        if (!strcmp(a + 7, "gpu-process")) { nvmtl_fs_gpu_start(); nvmtl_rw_hook_contents(); nvmtl_pitch_start(); }
        return;
    }
    nvmtl_fs_app_start();
}
// </wtl>
