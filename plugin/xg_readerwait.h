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
//    surface may be read with the CPU right after "scheduled", and IOSurfaceLock does not wait for the GPU here. The Chromium-family
//    GPU helpers (Chrome, Electron, Helium) are the exception: they hand their IOSurfaces to a CALayerHost and never CPU-read a
//    presented surface in that process, so their surfaces count as layers too (NVMTL_READER_CHROMIUM=0 opts out; upstream #63).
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
@interface NVMTLCommandBuffer () { @public NSMutableArray *_rwReads; uint64_t _rwLeftAt, _rwAt; uint32_t _rwId, _rwAsked; BOOL _rwLeaves; } @end
@interface NVMTLTexture () { @public uint32_t _rwSeen; int8_t _rwLayer; } @end
static _Atomic unsigned gRwOut, gRwLeft; static _Atomic uint64_t gRwLateUntil;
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
    nvmtl_rw_say_late();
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
    unsigned pollus = 50;   // back off while waiting: a surface finishing in 20 ms was polled 400 times at a fixed 50 us
    for (NVMTLTexture *r in cb->_rwReads) for (;;) {
        nvmtl_busy_tag t;
        if (!nvmtl_busy_read(r->_surf, r->_plane, &t) || t.done) break;
        const uint64_t raw = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
        if (t.stamp_ns <= raw && raw - t.stamp_ns > NVMTL_BUSY_STALE_NS) break;   // its app is gone
        if (nvmtl_rw_now() - t0 > NVMTL_RW_MAX_NS) { given = YES; break; }
        waited = YES; usleep(pollus); if (pollus < 250) pollus += 25;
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
// Chromium-family GPU helpers (Chrome/Electron/Helium): their GPU process presents IOSurfaces through a
// CALayerHost and does not CPU-read them there, so the compositor is their only reader, like a CA drawable
// (upstream #63). OPT-IN ONLY for now (NVMTL_READER_CHROMIUM=1): with the scope on, Helium's GPU process
// crashed under debug-timing runs; the leave-path race is not root-caused yet, so nothing outside an
// explicit test opts in. WebKit.GPU and WindowServer never match.
static BOOL nvmtl_rw_chromium(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("NVMTL_READER_CHROMIUM");
        v = e && e[0] == '1' ? 1 : 0;
    }
    return v == 1;
}
static BOOL nvmtl_rw_layer(NVMTLTexture *r) {
    if (!r->_surf || !r->_hostImg) return NO;
    if (!r->_rwLayer) {
        CFTypeRef n = IOSurfaceCopyValue(r->_surf, kIOSurfaceName);
        const BOOL wippet = n && CFGetTypeID(n) == CFStringGetTypeID() && CFEqual(n, CFSTR("CA Whippet Drawable"));
        static int dbg = -1; if (dbg < 0) { const char *e = getenv("NVMTL_RW_DEBUG"); dbg = e && e[0] == '1'; }
        if (dbg && n && CFGetTypeID(n) == CFStringGetTypeID()) {
            static NSMutableSet *seen; static pthread_mutex_t seenLock = PTHREAD_MUTEX_INITIALIZER;
            NSString *name = (__bridge NSString *)n;
            pthread_mutex_lock(&seenLock);
            if (!seen) seen = [NSMutableSet new];
            if (![seen containsObject:name] && seen.count < 32) {
                [seen addObject:name];
                fprintf(stderr, "NVMTL[%d]: RWDEBUG surface name \"%s\" chromium=%d in %s\n",
                        getpid(), [name UTF8String] ?: "(null)", nvmtl_rw_chromium(), getprogname() ?: "?");
                fflush(stderr);
            }
            pthread_mutex_unlock(&seenLock);
        }
        r->_rwLayer = (wippet || nvmtl_rw_chromium()) ? 1 : 2;
        if (n) CFRelease(n);
    }
    return r->_rwLayer == 1;
}
static BOOL nvmtl_busy_marks_on(void);   // NVMTLEventSync.m
static BOOL nvmtl_rw_leave(NVMTLCommandBuffer *cb) {   // at commit, before the last part is sealed
    const int key = nvmtl_rw_ws() ? 0 : nvmtl_rw_key();
    if (!key || !nvmtl_busy_marks_on() || cb->_parts.count || !cb->_surfDirty.count || cb->_presentations.count || cb->_present || cb->_scheduleAfterPublish) return NO;
    for (NVMTLTexture *t in cb->_surfDirty) if (!nvmtl_rw_layer(t->_parent ? t->_parent : t)) return NO;
    const uint64_t now = cb->_rwAt = nvmtl_rw_now();
    static _Atomic unsigned why[3];   // waited for: the compositor said nothing, a late window, enough on their way
    if (key < 2) {
        const int w = !nvmtl_rw_told() ? 0 : now < atomic_load(&gRwLateUntil) ? 1 : atomic_load(&gRwOut) >= nvmtl_rw_most(atomic_load(&gRwLateNs)) ? 2 : -1;
        if (w >= 0) { atomic_fetch_add(&why[w], 1); return NO; }
    }
    atomic_fetch_add(&gRwOut, 1); cb->_rwLeftAt = now; cb->_rwLeaves = YES;
    const unsigned n = atomic_fetch_add(&gRwLeft, 1) + 1;
    if (n == 1 || n % NVMTL_RW_TELL == 0) nvlog_every("reader-waits: %u window updates handed over without waiting; waited for: %u nobody waits, %u after a late one, %u enough on their way", n, atomic_load(&why[0]), atomic_load(&why[1]), atomic_load(&why[2]));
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
// Someone waits for "scheduled" on a command buffer that was let go. CoreAnimation's worker asks once, right after its own commit; it
// asks again on behalf of a caller this stack does not show, which may be a CPU read.
static void nvmtl_rw_asked(NVMTLCommandBuffer *cb) {
    if (!cb->_rwLeftAt) return;
    const BOOL first = cb->_rwAsked++ == 0;
    if (nvmtl_rw_key() == 3) return;
    // Chromium scope deliberately does NOT return here yet: faking "scheduled" before execution lets the
    // app reuse/release the surface while the GPU still draws it (bisecting a GPU-process crash, #63).
    void *b[40]; const int n = backtrace(b, 40);
    for (int i = 1; i < n; i++) { const int w = nvmtl_rw_who(b[i]); if (w == 1 || (w == 2 && first)) return; }
    static _Atomic unsigned reads; const unsigned k = atomic_fetch_add(&reads, 1) + 1;
    if (k <= 2 || k % 5000 == 0) nvlog("reader-waits: %u times the GPU was waited for, a window may be read by the CPU", k);
    [cb waitUntilCompleted];
}
static void nvmtl_rw_landed(NVMTLCommandBuffer *cb) {
    if (!cb->_rwAt) return;   // not a layer's
    const uint64_t now = nvmtl_rw_now();
    static _Atomic int score;   // two finishing at once may lose one count
    const uint64_t took = now - cb->_rwAt, limit = atomic_load(&gRwLateNs); int k = atomic_load(&score);
    if (limit ? nvmtl_rw_slow(&k, took, limit) : took > NVMTL_RW_LATE_NS) atomic_store(&gRwLateUntil, now + NVMTL_RW_BACK_NS);
    atomic_store(&score, k);
    cb->_rwAt = 0;
    if (cb->_rwLeftAt) { cb->_rwLeftAt = 0; atomic_fetch_sub(&gRwOut, 1); }
}
#endif
