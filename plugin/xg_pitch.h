// <wtl> Rows that do not fall on top of each other in the sampler's cache: the surfaces of Chrome, Electron and Safari.
//
// A linear surface whose rows are a multiple of 1024 bytes apart (2048 and up) is read 4 to 5 times slower whenever it lands on the screen
// at a row that is not a multiple of 4: 230 -> 1270 us per million pixels, whatever the filter and the MOCS (measured on 8086:a78b, Gen12.2).
// The sampler works on groups of 4 rows; out of step it needs 8 at once, and at that pitch they all fall into the same set of its cache.
// 4 bytes a pixel: the widths 512, 1024, 1280, 2560, 3840... 64 bytes more per row are enough (every other pitch from 12800 to 16448 is fast).
// Pages scroll to any row, so WindowServer paid for it in 3 positions out of 4: at 4K, 9.3 ms instead of 3.0 for a page in four pieces.
//
// The surface has to be made with the longer row, by the process that makes it. IOSurfaceCreate goes through -[IOSurface initWithProperties:].
// Only for the GPU processes of Chromium and WebKit, which ask the surface for its row length afterwards; never for a surface with planes,
// one over memory that already exists, one named by CoreVideo (it keeps the number it asked for) or one with a property not in the list below.
// 134217728 in xe-live's second number turns it off, read when a process starts; NVMTL_ROW_GAP=0|1 for one process.
static BOOL nvmtl_pitch_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("NVMTL_ROW_GAP"); on = e && (*e == '0' || *e == '1') ? *e - '0' : nvmtl_xe_on() && !(nvmtl_xe_opt() & 134217728u); }
    return on;
}
static long nvmtl_pitch_num(NSDictionary *p, NSString *k) { id v = p[k]; return [v isKindOfClass:NSNumber.class] ? [v longValue] : 0; }
// the same properties with 64 bytes more per row, or nil to leave them alone
static NSDictionary *nvmtl_pitch_props(NSDictionary *p) {
    static NSSet *known; static dispatch_once_t once;
    dispatch_once(&once, ^{ known = [NSSet setWithObjects:@"IOSurfaceWidth", @"IOSurfaceHeight", @"IOSurfaceBytesPerElement", @"IOSurfaceBytesPerRow", @"IOSurfaceAllocSize", @"IOSurfacePixelFormat",
        @"IOSurfaceCacheMode", @"IOSurfaceMapCacheAttribute", @"IOSurfacePixelSizeCastingAllowed", @"IOSurfaceName", @"IOSurfaceElementWidth", @"IOSurfaceElementHeight", nil]; });
    if (![p isKindOfClass:NSDictionary.class]) return nil;
    const long w = nvmtl_pitch_num(p, @"IOSurfaceWidth"), h = nvmtl_pitch_num(p, @"IOSurfaceHeight"), e = nvmtl_pitch_num(p, @"IOSurfaceBytesPerElement"), size = nvmtl_pitch_num(p, @"IOSurfaceAllocSize");
    if (w <= 0 || w > 16384 || h < 8 || h > 16384 || (e != 4 && e != 8)) return nil;
    long row = nvmtl_pitch_num(p, @"IOSurfaceBytesPerRow"); if (!row) row = (w * e + 63) & ~63l;
    if (row < 2048 || row % 1024 || row < w * e || row - w * e >= 64) return nil;   // longer than it has to be: somebody chose it
    for (NSString *k in p) {
        if (![known containsObject:k]) return nil;
        if (([k isEqualToString:@"IOSurfaceElementWidth"] || [k isEqualToString:@"IOSurfaceElementHeight"]) && nvmtl_pitch_num(p, k) != 1) return nil;
    }
    if ([p[@"IOSurfaceName"] isEqual:@"CoreVideo"]) return nil;
    NSMutableDictionary *m = [p mutableCopy]; m[@"IOSurfaceBytesPerRow"] = @(row + 64);
    if (size) m[@"IOSurfaceAllocSize"] = @(MAX(size + 64 * h, (row + 64) * h));
    return m;
}
typedef id (*nvmtl_pitch_fn)(__attribute__((ns_consumed)) id, SEL, NSDictionary *) __attribute__((ns_returns_retained));   // what an init does with its object
static nvmtl_pitch_fn gPitchInit;
static id nvmtl_pitch_init(__attribute__((ns_consumed)) id self, SEL sel, NSDictionary *p) __attribute__((ns_returns_retained));
static id nvmtl_pitch_init(__attribute__((ns_consumed)) id self, SEL sel, NSDictionary *p) {
    NSDictionary *m = nvmtl_pitch_props(p); Class c = object_getClass(self);
    if (!m) return gPitchInit(self, sel, p);
    id s = gPitchInit(self, sel, m);
    if (!s) return gPitchInit([c alloc], sel, p);   // refused: as it was asked for
    static _Atomic int said; if (!atomic_fetch_add(&said, 1)) nvlog("surfaces: 64 bytes more per row where the pitch is a multiple of 1024 (first: %ld)", nvmtl_pitch_num(m, @"IOSurfaceBytesPerRow"));
    return s;
}
static void nvmtl_pitch_start(void) {
    Class c = objc_getClass("IOSurface"); Method m = c ? class_getInstanceMethod(c, sel_registerName("initWithProperties:")) : NULL;
    if (!m || gPitchInit || !nvmtl_pitch_on()) return;
    gPitchInit = (nvmtl_pitch_fn)method_getImplementation(m); method_setImplementation(m, (IMP)nvmtl_pitch_init);
}
// </wtl>
