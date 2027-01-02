/* xg_pagetile.h - the pieces of a Chromium page in Y tiles, in the surface's own pages. Included by NVMTLObjects.m.

   Chromium and every Electron app draw each piece of a page into an IOSurface and give it to a layer. That memory is linear, and the UHD pays for it twice: 0.71 ns
   a pixel to draw it and not 0.38, and when WindowServer draws the piece moved or scaled by less than a pixel, as in every step of an animation, 17 ms for a 4K
   screen of them and not 4.5 (13450HX). A piece fits Y tiles as it is: Chromium cuts them in whole steps of 64 pixels by 32 rows, and a tile is 128 bytes
   by 32 rows. So the same pages hold it in tiles, nothing is copied, and a mark on the surface says so to whoever lays an image over it next.

   Somebody who reads the surface without this driver sees scrambled pixels, so a surface is marked only
    - by Chromium's GPU process, before its first drawing, when nobody has written to it: what the CPU fills in stays as it is;
    - when it is cut like a piece that this process showed a moment ago, or nearly as high, for a window that changes size cuts them anew every few frames: not
      a video frame, a capture or a canvas of the whole screen;
    - while WindowServer says that it reads them (NVMTL_PT_NOTE, a time that goes stale), which it does not when another vendor's GPU shows a display, or could
      and its own plugin has not said that it reads them too (NVMTL_PT_OTHER).
   Off: 8388608 in the second number of xe-live (WindowServer stops asking, new pieces are linear again), or NVMTL_PAGE_TILED=0 for one process. 1 there
   skips the last two conditions, for a bench. */
#define NVMTL_PT_KEY   CFSTR("org.xegfx.tiles")
#define NVMTL_PT_NOTE  "org.xegfx.nvmtl.page-tiles"
#define NVMTL_PT_OTHER "org.xegfx.nvmtl.page-tiles.other"
#define NVMTL_PT_OFF   8388608u
#define NVMTL_PT_SIDE  1152u   // the shorter side of a piece at most: a quarter of a page's height, or a narrow column
static BOOL nvmtl_rw_chromium(void); static BOOL nvmtl_rw_told(void);
static BOOL nvmtl_pt_fits(IOSurfaceRef s, uint32_t w, uint32_t h, uint32_t bpp, size_t row) {
    // a row of tiles is the surface's own, less what is over a multiple of 128 bytes: IOSurface adds 64 to a row of whole KB (3840 pixels: 15424)
    return bpp == 4 && !(h & 31) && (row & ~(size_t)127) >= (size_t)w * 4 && IOSurfaceGetHeight(s) == h && IOSurfaceGetPlaneCount(s) <= 1 && IOSurfaceGetAllocSize(s) >= row * h;
}
// An image is laid over this surface: does it hold tiles? Asked at every wrap, by every process.
static int nvmtl_page_tiled(IOSurfaceRef s, uint32_t w, uint32_t h, uint32_t bpp, size_t row) {
    if (nvmtl_vk_vendor() != 0x8086 || !nvmtl_pt_fits(s, w, h, bpp, row)) return 0;
    CFTypeRef v = IOSurfaceCopyValue(s, NVMTL_PT_KEY); if (!v) return 0;
    CFRelease(v); return 1;
}
static int nvmtl_pt_token(void) { static int tok = -1; static dispatch_once_t once; dispatch_once(&once, ^{ int t; if (notify_register_check(NVMTL_PT_NOTE, &t) == NOTIFY_STATUS_OK) tok = t; }); return tok; }
static int nvmtl_pt_env(void) { static int env = -2; if (env == -2) { const char *e = getenv("NVMTL_PAGE_TILED"); env = e && (*e == '0' || *e == '1') ? *e - '0' : -1; } return env; }
// WindowServer: is there a GPU of another vendor that shows, or could come to show, these surfaces without knowing of the tiles?
static BOOL nvmtl_pt_foreign(const char *cls) {
    io_iterator_t it = 0; if (IOServiceGetMatchingServices(0, IOServiceMatching(cls), &it) != KERN_SUCCESS) return YES;
    BOOL y = NO;
    for (io_object_t o; !y && (o = IOIteratorNext(it)); IOObjectRelease(o)) {
        CFTypeRef v = IORegistryEntrySearchCFProperty(o, kIOServicePlane, CFSTR("vendor-id"), NULL, kIORegistryIterateRecursively | kIORegistryIterateParents); if (!v) continue;
        uint16_t id = 0; if (CFGetTypeID(v) == CFDataGetTypeID() && CFDataGetLength(v) >= 2) memcpy(&id, CFDataGetBytePtr(v), 2); CFRelease(v);
        y = id && id != 0x8086;
    }
    IOObjectRelease(it); return y;
}
static void nvmtl_pt_say(void) {   // with each of nvmtl_rw_say's notes, twice a second at most
    static _Atomic int ok = -1; static _Atomic unsigned n; const int t = nvmtl_pt_token(); if (t < 0) return;
    const BOOL on = nvmtl_xe_on() && !(nvmtl_xe_opt() & NVMTL_PT_OFF);
    if (on && !(atomic_fetch_add(&n, 1) & 3)) dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{   // the displays, every two seconds
        static int other = -2; if (other == -2 && notify_register_check(NVMTL_PT_OTHER, &other) != NOTIFY_STATUS_OK) other = -1;
        uint64_t says = 0; if (other >= 0) (void)notify_get_state(other, &says);
        const BOOL shows = nvmtl_pt_foreign("IODisplayConnect"), could = !shows && !says && nvmtl_pt_foreign("IOAccelerator"); const int y = !shows && !could;
        if (atomic_exchange(&ok, y) != y) nvlog_raw("pages in tiles: %s", y ? "this process reads them, Chromium may draw them" : shows ? "not asked for, a GPU of another vendor shows a display" : "not asked for, a GPU of another vendor does not read them");
    });
    (void)notify_set_state(t, on && atomic_load(&ok) == 1 ? nvmtl_rw_now() : 0);
}
static BOOL nvmtl_pt_told(void) {   // does the compositor read them? Asked four times a second at most
    static _Atomic uint64_t asked, state; const uint64_t now = nvmtl_rw_now(); uint64_t at = atomic_load(&asked);
    if ((!at || now - at > 250000000ull) && atomic_compare_exchange_strong(&asked, &at, now)) { uint64_t s = 0; const int t = nvmtl_pt_token(); if (t < 0 || notify_get_state(t, &s) != NOTIFY_STATUS_OK) s = 0; atomic_store(&state, s); }
    const uint64_t s = atomic_load(&state); return s && (s > now || now - s < NVMTL_RW_FRESH_NS);
}
// A pass into `r` is about to be recorded. Its first one, in a new piece of a page: the piece is in tiles from here on.
static BOOL nvmtl_pt_near(uint32_t h, uint32_t fmt) {
    const uint64_t now = nvmtl_rw_now(); BOOL y = NO; os_unfair_lock_lock(&gRwCutLock);
    for (int i = 0; i < 8 && !y; i++) y = gRwCut[i].at && gRwCut[i].fmt == fmt && now - gRwCut[i].at < 2000000000ull && (gRwCut[i].h > h ? gRwCut[i].h - h : h - gRwCut[i].h) <= 128;
    os_unfair_lock_unlock(&gRwCutLock); return y;
}
static void nvmtl_pt_born(NVMTLTexture *r) {
    if (r->_ptAsked || !nvmtl_rw_chromium()) return;
    r->_ptAsked = YES; const int env = nvmtl_pt_env(); nvk_image *i = &r->_i;
    if (!env || !r->_surf || !r->_hostImg || r->_plane || r->_tiledX || !i->linear || i->fmt != 44 /* VK_FORMAT_B8G8R8A8_UNORM */ || i->storage == 1) return;
    const uint32_t w = i->w, h = i->h; const size_t row = IOSurfaceGetBytesPerRow(r->_surf);
    if (w < 256 || (w & 31) || (uint64_t)w * h < 200000 || MIN(w, h) > NVMTL_PT_SIDE || !nvmtl_pt_fits(r->_surf, w, h, i->bpp, row)) return;
    static _Atomic unsigned made, no[4]; int why = -1;
    if (env != 1 && !nvmtl_pt_told()) why = 0;
    else if (env != 1 && !nvmtl_pt_near(h, IOSurfaceGetPixelFormat(r->_surf))) why = 1;
    else { nvmtl_busy_tag t; if (r->_drawn || IOSurfaceGetSeed(r->_surf) || nvmtl_busy_read(r->_surf, 0, &t) || nvmtl_vram_gen(r->_surf, 0)) why = 2;
        else if (__atomic_load_n(&r->_resRefs, __ATOMIC_ACQUIRE) || __atomic_load_n(&r->_nviews, __ATOMIC_ACQUIRE) || r->_resid || r->_ownView || r->_swzView || r->_tbView || r->_stTwin.img || r->_viewParent || r->_tileOther.img) why = 3; }
    if (why < 0 && nvmtl_vk_image_create_buffer_alias_y(w, h, i->fmt, i->bpp, 0, 0, 1, &r->_hostBuf, 0, row & ~(size_t)127, &r->_tileOther)) why = 3;
    if (why < 0) { const nvk_image old = *i; *i = r->_tileOther; r->_tileOther = old; r->_ptOn = YES; IOSurfaceSetValue(r->_surf, NVMTL_PT_KEY, kCFBooleanTrue); atomic_fetch_add(&made, 1); }
    else atomic_fetch_add(&no[why], 1);
    static _Atomic unsigned n; const unsigned k = atomic_fetch_add(&n, 1) + 1;
    if (k == 1 || k == 64 || !(k & 1023)) nvlog("pages in tiles: %u of %u new pieces (now %ux%u); in rows: %u the compositor does not ask for them, %u not cut like one shown, %u written to before, %u in use", atomic_load(&made), k, w, h,
        atomic_load(&no[0]), atomic_load(&no[1]), atomic_load(&no[2]), atomic_load(&no[3]));
}
