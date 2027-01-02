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
// Many pages arrange themselves only in a later task than the one that drew the first frame of the new size (React; Claude with an answer coming in).
// The picture waits for that second frame, for as long as the page took the last time; one that redraws all of itself all the time cannot be told
// apart this way and waits for three of its own frames (34 ms more, 350 at most).
// The two processes talk by notify(3): <..>.want.<pid> has the size, <..>.frame.<pid> says it is there. Outside a change nothing is walked.
// 67108864 in xe-live's second number turns it off; NVMTL_FULLSCREEN_PICTURE=0 for one process.
#include <crt_externs.h>
#include <pthread.h>
#define NVMTL_FS_WANT  "org.xegfx.fullscreen.want.%d"
#define NVMTL_FS_FRAME "org.xegfx.fullscreen.frame.%d"
#define NVMTL_FS_AFTER_MS 34
#define NVMTL_FS_WEAK_MS 200
#define NVMTL_FS_MOST_MS  500
#define NVMTL_FS_BUSY_MS  350
#define NVMTL_FS_PAUSE_MS 350
#define NVMTL_FS_LATE_MS 150
static BOOL nvmtl_fs_on(void) {
    static int env = -2; if (env == -2) { const char *e = getenv("NVMTL_FULLSCREEN_PICTURE"); env = e && (*e == '0' || *e == '1') ? *e - '0' : -1; }
    return env >= 0 ? env : nvmtl_xe_on() && !(nvmtl_xe_opt() & 67108864u);
}
static int nvmtl_fs_note(const char *f, int pid) { char n[80]; int t = -1; snprintf(n, sizeof n, f, pid); return notify_register_check(n, &t) == NOTIFY_STATUS_OK ? t : -1; }
static void nvmtl_fs_after(int ms, dispatch_block_t b) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ms * (int64_t)NSEC_PER_MSEC), dispatch_get_main_queue(), b); }

// ---- Chromium's GPU process: called before and after each -[CALayer setContents:], on its main thread
@protocol nvmtl_fs_transaction + (void)flush; + (BOOL)addCommitHandler:(void (^)(void))b forPhase:(unsigned)p; @end
#define NVMTL_FS_CA ((Class<nvmtl_fs_transaction>)objc_getClass("CATransaction"))   // QuartzCore is not linked
static struct { int want, frame; uint64_t size, until; BOOL pending; CFMutableSetRef old; Class plain; NSHashTable<CALayer *> *__strong roots;
    uint64_t beat[2][32], busy, told; unsigned beats[2], turn, nviews; struct { const void *root; double w, h; } view[8];
    double area[32], before; BOOL repaints, active; CFMutableSetRef seen; uint64_t first, next, last; unsigned big;   // this change: the first frame of the new size, and after how long the first and the last of the big ones that followed
    struct { BOOL known; uint64_t late; unsigned without; } learnt[2]; } gFs = { -1, -1 };   // 0: going back, 1: to full screen
static CALayer *nvmtl_fs_root(CALayer *l) { while (l.superlayer) l = l.superlayer; return l; }
static void nvmtl_fs_collect(CALayer *l, CFMutableSetRef to) { id c = l.contents; if (c) CFSetAddValue(to, (__bridge void *)c); for (CALayer *s in l.sublayers) nvmtl_fs_collect(s, to); }
struct nvmtl_fs_sum { double w, h, fresh, old, right; };
// A page inside the window (Electron's views) is clipped to its own size, which the program changes by itself, later than the window.
static void nvmtl_fs_views(CALayer *l, CALayer *root, double w, double h) {   // those that go to an edge of the window, before the change
    if (l.masksToBounds && gFs.nviews < 8) {
        const CGRect r = [l convertRect:l.bounds toLayer:root]; const double x = r.origin.x + r.size.width, y = r.origin.y + r.size.height;
        if (r.size.width * r.size.height > w * h / 4 && (fabs(x - w) < 1.5 || fabs(y - h) < 1.5) && (w - r.size.width > 1.5 || h - r.size.height > 1.5)) {
            gFs.view[gFs.nviews].root = (__bridge void *)root; gFs.view[gFs.nviews].w = r.size.width; gFs.view[gFs.nviews++].h = r.size.height; }
    }
    for (CALayer *s in l.sublayers) nvmtl_fs_views(s, root, w, h);
}
static BOOL nvmtl_fs_behind(CALayer *l, CALayer *root) {   // one still has the size it had
    if (l.masksToBounds) for (unsigned i = 0; i < gFs.nviews; i++) if (gFs.view[i].root == (__bridge void *)root && fabs(l.bounds.size.width - gFs.view[i].w) < 1 && fabs(l.bounds.size.height - gFs.view[i].h) < 1) return YES;
    for (CALayer *s in l.sublayers) if (nvmtl_fs_behind(s, root)) return YES;
    return NO;
}
static uint64_t nvmtl_fs_busy(uint64_t now) {   // ns to wait for a page that has drawn all through the last second, without a pause
    unsigned n = 0, film = 0; uint64_t next = now, last = 0; const uint64_t from = now > NSEC_PER_SEC ? now - NSEC_PER_SEC : 0;
    for (unsigned i = 0; i < 32; i++) {   // from the newest
        const uint64_t b = gFs.beat[0][(gFs.beats[0] - i) % 32]; if (b < from) break;
        if (next - b > NVMTL_FS_PAUSE_MS * NSEC_PER_MSEC) return 0;
        if (!n++) last = b;
        next = b;
    }
    for (unsigned i = 0; i < 32; i++) film += gFs.beat[1][i] >= from && gFs.beat[1][i];
    if (n < 4 || film >= n || (n < 32 && next - from > NVMTL_FS_PAUSE_MS * NSEC_PER_MSEC)) return 0;
    return MIN(3 * (last - next) / (n - 1) + NVMTL_FS_AFTER_MS * NSEC_PER_MSEC, NVMTL_FS_BUSY_MS * NSEC_PER_MSEC);
}
static void nvmtl_fs_add(CALayer *l, CALayer *root, struct nvmtl_fs_sum *z, CFSetRef old) {
    id c = l.contents;
    if (c || (!l.sublayers.count && object_getClass(l) != gFs.plain)) {   // or a video: a layer of another class
        const CGRect r = [l convertRect:l.bounds toLayer:root]; const double x = r.origin.x + r.size.width, y = r.origin.y + r.size.height; z->w = MAX(z->w, x); z->h = MAX(z->h, y);
        if (c && CFGetTypeID((__bridge CFTypeRef)c) == IOSurfaceGetTypeID() && IOSurfaceGetWidth((__bridge IOSurfaceRef)c) > 64) {   // smaller ones are plain colours
            const double a = r.size.width * r.size.height;
            if (old && CFSetContainsValue(old, (__bridge void *)c)) z->old += a; else { z->fresh += a; z->right = MAX(z->right, x); }
        }
    }
    for (CALayer *s in l.sublayers) nvmtl_fs_add(s, root, z, old);
}
static void nvmtl_fs_tell(uint64_t what) { notify_set_state(gFs.frame, what); char n[80]; snprintf(n, sizeof n, NVMTL_FS_FRAME, getppid()); notify_post(n); }
static int nvmtl_fs_way(void) { return (double)(gFs.size >> 32) * (double)(uint32_t)gFs.size >= gFs.before * .99; }
static void nvmtl_fs_forget(void) {
    if (gFs.size && gFs.first && !gFs.repaints) {   // what this page did, for its next change
        __typeof__(gFs.learnt[0]) *k = &gFs.learnt[nvmtl_fs_way()];
        if (gFs.big) { k->late = MIN(gFs.next * 13 / 10 + 30 * NSEC_PER_MSEC, NVMTL_FS_BUSY_MS * NSEC_PER_MSEC); k->without = 0; }
        else if (!k->late || ++k->without > 1) k->late = 0;
        k->known = YES;
    }
    if (gFs.size && gFs.first) nvmtl_fs_tell(5 | (uint64_t)MIN(gFs.big, 255u) << 8 | MIN(gFs.next / NSEC_PER_MSEC, 9999ull) << 16 | MIN(gFs.last / NSEC_PER_MSEC, 9999ull) << 32 | (uint64_t)gFs.repaints << 48 | (uint64_t)gFs.active << 49);   // for the log
    gFs.size = gFs.first = gFs.next = gFs.last = 0; gFs.big = 0; if (gFs.old) CFSetRemoveAllValues(gFs.old); if (gFs.seen) CFSetRemoveAllValues(gFs.seen);
}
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
        nvmtl_fs_forget(); gFs.busy = nvmtl_fs_busy(now); gFs.nviews = 0; gFs.before = 0; unsigned n = 0, all = 0;
        for (unsigned i = 0; i < 32; i++) if (gFs.beat[0][i] && gFs.beat[0][i] + NSEC_PER_SEC > now) { n++; all += gFs.area[i] > .5; }
        gFs.repaints = n > 3 && all * 2 > n; gFs.active = gFs.beat[0][gFs.beats[0] % 32] + 2 * NSEC_PER_SEC > now && gFs.beats[0];
        if (!gFs.old) gFs.old = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);   // kept alive: a new surface must not get the address of an old one
        if (!gFs.seen) gFs.seen = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
        for (CALayer *root in gFs.roots) { nvmtl_fs_collect(root, gFs.old); struct nvmtl_fs_sum z = { 0 }; nvmtl_fs_add(root, root, &z, gFs.old); nvmtl_fs_views(root, root, z.w, z.h); gFs.before = MAX(gFs.before, z.w * z.h); }
        nvmtl_fs_after(NVMTL_FS_MOST_MS + 200, ^{ if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) > gFs.until) nvmtl_fs_forget(); });
    }
    if (gFs.size != s) { gFs.turn++; gFs.told = gFs.first = gFs.next = gFs.last = 0; gFs.big = 0; }
    gFs.size = s; gFs.until = now + (NVMTL_FS_MOST_MS + 100) * 1000000ull;
}
static void nvmtl_fs_beat(CALayer *l) {   // a frame of the page (0), or of a video (1): that fills all it is clipped to, and a good part of the window
    CALayer *s = l.superlayer, *w; while (s && !s.masksToBounds) s = s.superlayer; if (!s) return;
    const CGSize z = [l convertRect:l.bounds toLayer:s].size, c = s.bounds.size;   // a video is small and stretched
    const double a = z.width * z.height; if (a <= 0) return;
    w = s; for (CALayer *u = s.superlayer; u; u = u.superlayer) if (u.masksToBounds) w = u;
    const BOOL all = a >= .9 * c.width * c.height, film = all && a > .25 * w.bounds.size.width * w.bounds.size.height; if (all && !film) return;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (now - gFs.beat[film][gFs.beats[film] % 32] > 4 * NSEC_PER_MSEC) { gFs.beat[film][++gFs.beats[film] % 32] = now; if (!film) gFs.area[gFs.beats[0] % 32] = 0; }   // many layers, one frame
    if (!film) gFs.area[gFs.beats[0] % 32] += a / MAX(w.bounds.size.width * w.bounds.size.height, 1);
}
static void nvmtl_fs_given(CALayer *l) {
    if (!gFs.size && gFs.want >= 0 && pthread_main_np()) nvmtl_fs_beat(l);
    if (!gFs.size || gFs.pending || !pthread_main_np()) return;
    if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) > gFs.until) { nvmtl_fs_forget(); return; }
    gFs.pending = YES;
    [NVMTL_FS_CA addCommitHandler:^{   // once WindowServer has it
        gFs.pending = NO; if (!gFs.size) return;
        CALayer *root = nvmtl_fs_root(l); struct nvmtl_fs_sum z = { 0 }; nvmtl_fs_add(root, root, &z, gFs.old);
        // 2: drawn anew, for the most part, up to the right edge (a page is given an in-between size first, and only the last one reaches it).
        // 1: nothing old, but not known to be the last: that, or a video alone.
        const double dw = z.w - (double)(gFs.size >> 32), dh = z.h - (double)(uint32_t)gFs.size;   // a video of 1080 lines has 1088
        if (dw < -1.5 || dh < -1.5 || dw > 9 || dh > 9 || z.fresh < z.old || nvmtl_fs_behind(root, root)) return;
        if (z.fresh <= z.old || z.right < z.w - 2) { if (!gFs.told) nvmtl_fs_tell(1); return; }
        // The first frame of the new size often has the old arrangement: many pages put themselves in order in a later task. That shows as one more
        // frame with most of it drawn anew. It is waited for as long as this page took the last time; at the first change, or if it drew just before, a little.
        const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); const BOOL first = !gFs.first; __typeof__(gFs.learnt[0]) *k = &gFs.learnt[nvmtl_fs_way()];
        if (first) gFs.first = now;
        else { struct nvmtl_fs_sum y = { 0 }; nvmtl_fs_add(root, root, &y, gFs.seen); if (y.fresh > .4 * (y.fresh + y.old)) { gFs.last = now - gFs.first; if (!gFs.big++) gFs.next = gFs.last; } }
        CFSetRemoveAllValues(gFs.seen); nvmtl_fs_collect(root, gFs.seen);
        if (first) {
            uint64_t most = gFs.repaints ? 0 : k->known ? k->late : NVMTL_FS_LATE_MS * NSEC_PER_MSEC; if (gFs.active && !gFs.repaints) most = MAX(most, NVMTL_FS_LATE_MS * NSEC_PER_MSEC);
            most = MAX(most, gFs.busy); if (!most) gFs.told = 2;
            else { gFs.told = 1; nvmtl_fs_tell(4); const unsigned turn = gFs.turn; nvmtl_fs_after((int)(most / NSEC_PER_MSEC), ^{ if (gFs.turn == turn && gFs.size && gFs.told != 2) { gFs.told = 2; nvmtl_fs_tell(2); } }); }
        } else if (gFs.told != 2 && !gFs.repaints && gFs.big) gFs.told = 2;
        if (gFs.told == 2) nvmtl_fs_tell(2);   // at every frame: the first may come before the other side holds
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
static IMP gFsOcclusion, gFsHold; static dispatch_block_t gFsLet; static uint64_t gFsSince, gFsTurn, gFsWeak, gFsThere, gFsTook; static const char *gFsWhy; static NSInteger gFsHeld; static int gFsWant = -1, gFsFrame = -1;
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
    gFsTook = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - gFsSince) / 1000000; gFsWhy = why; nvlog("full screen: picture held %llu ms (%s)", (unsigned long long)gFsTook, why); b();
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
            uint64_t s = 0; notify_get_state(k, &s); const uint64_t turn = gFsTurn;
            if ((s & 255) == 5) {   // it is over: one line for each change, to tell why one went wrong
                if (gFsWhy) nvlog_raw("full screen: picture held %llu ms (%s); after its first frame the page drew itself anew %u time(s), %u to %u ms later%s%s", (unsigned long long)gFsTook, gFsWhy,
                                      (unsigned)(s >> 8 & 255), (unsigned)(s >> 16 & 0xffff), (unsigned)(s >> 32 & 0xffff), s >> 49 & 1 ? ", was busy" : "", s >> 48 & 1 ? ", redraws all of itself" : "");
                gFsWhy = NULL; return;
            }
            if (!gFsLet) return;
            if (s == 4) { gFsThere = turn; return; }
            if (s != 2) { if (gFsWeak == turn) return; gFsWeak = turn; }   // from the first of these
            nvmtl_fs_after(s == 2 ? NVMTL_FS_AFTER_MS : NVMTL_FS_WEAK_MS, ^{ if (gFsTurn == turn && (s == 2 || gFsThere != turn)) nvmtl_fs_let(s == 2 ? "the new page" : "nothing old"); });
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
