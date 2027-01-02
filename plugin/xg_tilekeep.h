// xg_tilekeep.h - an app's window painted over, in a tiled image that stays from one command buffer to the next (<wtl>). Included by nvmtl_vk.c.
//
// An app's surface is linear memory, where the UHD draws one pixel a clock, and four in a tiled image. Painting one layer over what a window already
// shows (a page with a caret, a bar that moves, a list that scrolls by a strip) goes straight to the surface, because taking its pixels to a tiled
// image first costs what the faster drawing saves (xg_apptile.h). Here the tiled image of the last command buffer is kept: it already holds the whole
// window, so nothing is copied in, and only what was drawn is copied back, as always. The surface is right after every command buffer.
//
// Right or slow, never old. Whether the image still holds the window is decided when the command buffer is submitted, under the lock that orders the
// submissions, and if it does not, all of it is copied in by a command buffer that goes ahead. It does not when, since the last time,
//  - anything of this process but a pass drawn in the image wrote the surface: a blit, a kernel, a pass of another shape, a replaceRegion (xg_tk_wrote);
//  - its seed moved by more than this driver's own completions move it: every CPU lock for writing does, in any process (nvmtl_vk_tk_bump);
//  - the mark that each commit leaves on a surface is not the one this process left last: another process or the other GPU (nvmtl_vk_tk_tag).
// The last two also count against the surface, and the second time it is left alone for good. A surface gets its image only after XG_TK_CLEAN command
// buffers in a row that did nothing but paint over a good part of it, with nobody else in between. Never for one that a shader may write (marked when such a
// texture is made), and in no window of a process that gave the GPU a surface's memory as a plain buffer (nvmtl_vk_tk_alien).
// The image is compressed, or not and copied as plain memory (xg_raw_copy). Compression makes layer over layer cheaper, plain memory the copy that ends
// each command buffer: a window painted with one draw at a time gets the second kind, and changes kind when its habits do (xg_tk_few). With two
// draws (Electron at 3840x2160) the first kind was already the better one.
// Every app, unless xe-live says 0 or its second number has 8192. NVMTL_TILE_KEEP=0 for one process.
#include <IOSurface/IOSurface.h>
#include <sys/sysctl.h>
enum { XG_TK_MAX = 64, XG_TK_IMGS = 64, XG_TK_CLEAN = 3, XG_TK_STRIKES = 2, XG_TK_LEFT = 4, XG_TK_FEW = 1, XG_TK_TO_RAW = 30, XG_TK_TO_CCS = 8 };
#define XG_TK_SHARE 64                         // memory of all the images: this part of the computer's, 256 MB of 16 GB, for as long as something is being painted
#define XG_TK_IDLE  (2000ull * 1000 * 1000)    // nothing large painted for this long: the image goes
#define XG_TK_MARK  CFSTR("org.xegfx.shader-writes")
typedef struct nvmtl_tk { nvk_image img; uint32_t id, w, h, fmt, seed; int refs, bumping; uint8_t making, valid, ban, clean, strikes, left, fresh, odd; int8_t few; uint64_t tag, big, seen; } nvmtl_tk;
typedef struct { nvmtl_lsh_entry e; nvmtl_tk *k; } nvmtl_tk_use;   // a command buffer's own copy of the image's record, whose layout it follows; starts as an nvmtl_lsh_entry
static nvmtl_tk g_tk[XG_TK_MAX]; static pthread_mutex_t g_tk_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int g_tk_alien, g_tk_any; static int g_tk_timer;
static _Atomic uint64_t g_tk_stat[9];   // command buffers in a kept image, those that had to copy in, kpx copied in, strikes by the seed, by the mark, images made, no room, a completion in the way, images of the other kind
int nvmtl_src_stamp(IOSurfaceRef s, uint32_t plane, uint64_t out[4]);

int nvmtl_vk_tk_on(void)
{
    static int env = -1;
    if (env < 0) {
        const char *e = getenv("NVMTL_TILE_KEEP"), *b = getenv("NVMTL_SURFACE_BUSY");
        env = nvmtl_vk_vendor() == 0x8086 && !(getprogname() && !strcmp(getprogname(), "WindowServer")) && nvmtl_hz_mode() <= 0 && nvmtl_scr_on() == 3 && !(b && b[0] == '0')
            && (e && *e ? e[0] != '0' : !(nvmtl_xe_opt_start() & 8192u));
    }
    return env && !atomic_load(&g_tk_alien);
}
static void xg_tk_say(int force)
{
    const uint64_t n = atomic_load(&g_tk_stat[0]); if (!force && n != 1 && n != 64 && (n & 1023)) return;
#define V(i) ((unsigned long long)atomic_load(&g_tk_stat[i]))
    nvlog_raw("window kept in tiles: %llu command buffers, %llu copied it in (%llu Mpx), %llu images (%llu to change kind); written by others: %llu by the seed, %llu by the mark; %llu no room, %llu waited for a completion",
        V(0), V(1), V(2) / 1000, V(5), V(8), V(3), V(4), V(6), V(7));
#undef V
}
static uint64_t xg_tk_room(void) { static uint64_t n; if (!n) { uint64_t m = 0; size_t z = sizeof m; if (sysctlbyname("hw.memsize", &m, &z, NULL, 0) || !m) m = 8ull << 30; n = m / XG_TK_SHARE; } return n; }
static nvmtl_tk *xg_tk_find(uint32_t id) { for (int i = 0; i < XG_TK_MAX; i++) if (g_tk[i].id == id) return &g_tk[i]; return NULL; }
static void xg_tk_few(nvmtl_tk *k, uint32_t draws) { k->few = draws <= XG_TK_FEW ? (int8_t)(MIN(MAX(k->few, 0), 99) + 1) : (int8_t)(MAX(MIN(k->few, 0), -99) - 1); }   // command buffers in a row with few draws, or below 0 with many
static void xg_tk_strike(nvmtl_tk *k, int why) { k->valid = k->clean = 0; atomic_fetch_add(&g_tk_stat[why], 1); if (++k->strikes >= XG_TK_STRIKES) k->ban = 1; }
static void xg_tk_rest(void *unused)
{
    nvk_image old[XG_TK_MAX]; unsigned n = 0; int left = 0; const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); (void)unused;
    pthread_mutex_lock(&g_tk_lock);
    for (int i = 0; i < XG_TK_MAX; i++) { nvmtl_tk *k = &g_tk[i];
        if (k->img.img && !k->refs && now - k->big > XG_TK_IDLE) { old[n++] = k->img; memset(&k->img, 0, sizeof k->img); k->valid = k->clean = 0; }
        left |= k->img.img != NULL; }
    g_tk_timer = left;
    pthread_mutex_unlock(&g_tk_lock);
    for (unsigned i = 0; i < n; i++) nvmtl_vk_image_destroy(&old[i]);
    static int said; if (n && said++ < 4) nvlog_raw("window kept in tiles: at rest, %u images given back, %s", n, left ? "others still in use" : "none left");
    if (left) dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 1000000000), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), NULL, xg_tk_rest);
}
// A pass of c draws the surface id, t: the image to draw in, when the surface has one or has earned it.
static nvmtl_tk_use *xg_tk_want(const nvk_image *t, uint32_t id)
{
    if (!atomic_load(&g_tk_any) || t->bpp != 4 || xg_copy_order(t->fmt) < 0 || !nvmtl_vk_tk_on()) return NULL;
    nvmtl_tk_use *u = NULL; nvmtl_tk *k; int make = 0, timer = 0; nvk_image old; memset(&old, 0, sizeof old);
    pthread_mutex_lock(&g_tk_lock);
    k = xg_tk_find(id);
    if (!k || k->ban || k->making || k->w != t->w || k->h != t->h || k->fmt != t->fmt || !(k->valid || k->clean >= XG_TK_CLEAN)) k = NULL;
    if (k && k->img.img && !k->refs && xg_copy_on(XG_COPY_RAW) && (k->img.raw_buf ? k->few <= -XG_TK_TO_CCS : k->few >= XG_TK_TO_RAW && !k->odd)) { old = k->img; memset(&k->img, 0, sizeof k->img); k->valid = 0; atomic_fetch_add(&g_tk_stat[8], 1); }
    if (k && !k->img.img) {
        uint64_t sum = 4ull * t->w * t->h; int n = 0; for (int i = 0; i < XG_TK_MAX; i++) if (g_tk[i].img.img || g_tk[i].making) { n++; sum += 4ull * g_tk[i].w * g_tk[i].h; }
        if (n >= XG_TK_IMGS || sum > xg_tk_room()) { atomic_fetch_add(&g_tk_stat[6], 1); k = NULL; } else make = k->making = 1;
    }
    if (k) k->refs++;
    const int raw = k && k->few >= XG_TK_CLEAN && xg_copy_on(XG_COPY_RAW);
    pthread_mutex_unlock(&g_tk_lock);
    if (old.img) nvmtl_vk_image_destroy(&old);   // no command buffer has it: refs was 0
    if (!k) return NULL;
    if (make) {
        nvk_image img; memset(&img, 0, sizeof img);
        t_img_one_fmt = nvmtl_one_fmt_on() && nvmtl_plain8(t->fmt); t_img_raw = raw; const int bad = nvmtl_vk_image_create_typed(t->w, t->h, t->fmt, t->bpp, 0, 1, 0, 2, 1, &img); t_img_one_fmt = t_img_raw = 0;
        pthread_mutex_lock(&g_tk_lock);
        k->making = 0; k->valid = 0; k->big = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); if (bad) { k->ban = 1; k->refs--; } else { k->img = img; k->odd = raw && !img.raw_buf; if (!g_tk_timer) timer = g_tk_timer = 1; }
        pthread_mutex_unlock(&g_tk_lock);
        if (bad) return NULL;
        atomic_fetch_add(&g_tk_stat[5], 1);
        if (timer) dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 2000000000), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), NULL, xg_tk_rest);
    }
    u = calloc(1, sizeof *u);
    if (!u) { pthread_mutex_lock(&g_tk_lock); k->refs--; pthread_mutex_unlock(&g_tk_lock); return NULL; }
    u->k = k; u->e.img = k->img; u->e.fmt = k->fmt; u->e.w = k->w; u->e.h = k->h;   // the image cannot go while refs counts this
    return u;
}
static void xg_tk_release(nvk_cmdbuf *c)   // the command buffer completed, or never went
{
    nvmtl_tk_use *u = (nvmtl_tk_use *)c->tk; c->ntkw = c->tkw_over = 0; if (!u) return; c->tk = NULL;
    pthread_mutex_lock(&g_tk_lock); u->k->refs--; pthread_mutex_unlock(&g_tk_lock);
    free(u);
}
// The surfaces a command buffer about to be submitted writes, all of them.
void nvmtl_vk_tk_writes(nvk_cmdbuf *c, void *surf, uint32_t plane)
{
    for (unsigned i = 0; i < c->ntkw; i++) if (c->tkw[i] == surf) return;
    if (c->ntkw < sizeof c->tkw / sizeof c->tkw[0]) { c->tkwp[c->ntkw] = plane; c->tkw[c->ntkw++] = surf; } else c->tkw_over = 1;
}
// This process wrote the surface outside a command buffer (replaceRegion): called before and after.
void nvmtl_vk_tk_wrote(uint32_t id)
{
    if (!atomic_load(&g_tk_any)) return;
    pthread_mutex_lock(&g_tk_lock); nvmtl_tk *k = xg_tk_find(id); if (k) k->valid = k->clean = 0; pthread_mutex_unlock(&g_tk_lock);
}
// This driver is about to move the seed of a surface it finished drawing (got 0), and moved it to got.
void nvmtl_vk_tk_bump(uint32_t id, int before, uint32_t got)
{
    if (!atomic_load(&g_tk_any)) return;
    pthread_mutex_lock(&g_tk_lock); nvmtl_tk *k = xg_tk_find(id);
    if (k && before) k->bumping++;
    else if (k) {
        if (k->bumping) k->bumping--;
        if (got == k->seed + 1) k->seed = got;
        else if (got && (int32_t)(got - k->seed) > 1) {   // what is at or below k->seed was seen when the image was filled
            k->seed = got; if (k->bumping) k->valid = 0; else xg_tk_strike(k, 3);   // two completions at once and the other has yet to say so, or somebody locked it in between
        }
    }
    pthread_mutex_unlock(&g_tk_lock);
}
// A commit of this process is about to leave its mark `now` where it found `was`, 0 when that is no mark of this process and this GPU; none: there was no mark at all.
int nvmtl_vk_tk_has(uint32_t id) { if (!atomic_load(&g_tk_any)) return 0; pthread_mutex_lock(&g_tk_lock); const int y = xg_tk_find(id) != NULL; pthread_mutex_unlock(&g_tk_lock); return y; }
void nvmtl_vk_tk_tag(uint32_t id, uint64_t was, int none, uint64_t now)
{
    pthread_mutex_lock(&g_tk_lock); nvmtl_tk *k = xg_tk_find(id);
    if (k) {
        if (none) { k->valid = k->clean = k->strikes = k->left = k->ban = 0; k->bumping = 0; k->fresh = 1; }   // a new surface with the number of one that is gone
        else if (k->tag && was != k->tag) { xg_tk_strike(k, 4); if (!was) k->ban = 1; }
        k->tag = now;
    }
    pthread_mutex_unlock(&g_tk_lock);
}
void nvmtl_vk_tk_alien(void) { if (!atomic_exchange(&g_tk_alien, 1)) nvlog_raw("window kept in tiles: off in this process, a surface's memory was given to the GPU as a buffer"); }
void nvmtl_vk_tk_shader_writes(void *surf)   // a texture a shader can write was made over it
{
    IOSurfaceSetValue((IOSurfaceRef)surf, XG_TK_MARK, kCFBooleanTrue);
    pthread_mutex_lock(&g_tk_lock); nvmtl_tk *k = xg_tk_find(IOSurfaceGetID((IOSurfaceRef)surf)); if (k) { k->ban = 1; k->valid = 0; } pthread_mutex_unlock(&g_tk_lock);
}
// 1 when nobody but this driver moved the seed since the image was last right. A completion of an earlier command buffer may be between moving it and saying so.
static int xg_tk_seed_same(nvmtl_tk *k, IOSurfaceRef s)
{
    for (int i = 0; ; i++) {
        const uint32_t now = IOSurfaceGetSeed(s); if (now == k->seed) return 1;
        if (!k->bumping || i >= 40) { const int mine = k->bumping != 0; k->seed = now; return mine ? -1 : 0; }   // -1: cannot tell
        if (!i) atomic_fetch_add(&g_tk_stat[7], 1);
        pthread_mutex_unlock(&g_tk_lock); usleep(1); pthread_mutex_lock(&g_tk_lock);
    }
}
static VkCommandBuffer nvmtl_scr_copy_in(nvk_cmdbuf *c, const int32_t o[4], int zero);
// Under the lock of the submissions, for every command buffer that writes a surface: what the kept images hold after it, and the copy in that this one needs.
static VkCommandBuffer xg_tk_submit(nvk_cmdbuf *c)
{
    nvmtl_tk_use *u = (nvmtl_tk_use *)c->tk; if (!u && !c->ntkw && !c->tkw_over) return VK_NULL_HANDLE;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); int in = 0;
    const uint64_t area = nvmtl_r_area(c->scr_all), whole = (uint64_t)c->scr_w * c->scr_h; const int large = area >= XG_AT_MIN && area >= whole / 16;
    pthread_mutex_lock(&g_tk_lock);
    if (c->tkw_over) for (int i = 0; i < XG_TK_MAX; i++) if (!u || u->k != &g_tk[i]) g_tk[i].valid = g_tk[i].clean = 0;
    for (unsigned n = 0; n < c->ntkw; n++) {
        IOSurfaceRef s = (IOSurfaceRef)c->tkw[n]; const uint32_t id = IOSurfaceGetID(s); nvmtl_tk *k = xg_tk_find(id);
        const int mine = c->at_on == 3 && c->scr_tid == id && !c->scr_stray && c->scr_np, over = mine && !c->at_clr;   // all it did to this surface was to paint over it
        if (k) {
            if (k->fresh) { k->fresh = 0; k->valid = 0; k->seed = IOSurfaceGetSeed(s); }
            const int same = xg_tk_seed_same(k, s); k->seen = now;
            if (!same) xg_tk_strike(k, 3); else if (same < 0) k->valid = 0;
        }
        if (u && k == u->k) continue;   // below
        if (k && over && !k->refs && !k->img.img && !k->making && (k->w != c->scr_w || k->h != c->scr_h || k->fmt != c->at_fmt)) { memset(k, 0, sizeof *k); k = NULL; }   // another surface by now
        if (k && over) xg_tk_few(k, c->scr_nd);
        if (k) { k->valid = 0; k->clean = over ? (uint8_t)MIN(k->clean + large, 100) : mine ? k->clean : 0; continue; }   // cleared and drawn: neither for nor against
        if (!over || !large || c->tkwp[n] || c->at_fmt == VK_FORMAT_R8_UNORM) continue;
        for (int i = 0; i < XG_TK_MAX; i++) { nvmtl_tk *g = &g_tk[i]; if (!g->refs && !g->bumping && !g->img.img && !g->making && (!g->id || now - g->seen > 1000000000ull) && (!k || !g->id || (k->id && g->seen < k->seen))) k = g; }
        if (!k) continue;
        uint64_t t[4]; (void)nvmtl_src_stamp(s, 0, t); CFTypeRef w = IOSurfaceCopyValue(s, XG_TK_MARK);
        memset(k, 0, sizeof *k); k->id = id; k->w = c->scr_w; k->h = c->scr_h; k->fmt = c->at_fmt; k->seed = IOSurfaceGetSeed(s); k->seen = now; k->clean = 1; xg_tk_few(k, c->scr_nd); k->ban = w != NULL;
        k->tag = (uint32_t)t[3] == (uint32_t)getpid() ? t[1] : ~0ull; if (w) CFRelease(w);
        atomic_store(&g_tk_any, 1);
    }
    if (u) {
        xg_tk_few(u->k, c->scr_nd); in = !u->k->valid && !c->scr_clr; u->k->valid = !c->scr_stray && !u->k->ban; if (large) u->k->big = now;
        if (c->scr_stray) { u->k->clean = 0; if (++u->k->left >= XG_TK_LEFT) u->k->ban = 1; }   // it paints the window again after other work in the same command buffer: every time a copy in
    }
    pthread_mutex_unlock(&g_tk_lock);
    if (!u) return VK_NULL_HANDLE;
    atomic_fetch_add(&g_tk_stat[0], 1); if (in) { atomic_fetch_add(&g_tk_stat[1], 1); atomic_fetch_add(&g_tk_stat[2], whole / 1000); } xg_tk_say(0);
    if (!in) return VK_NULL_HANDLE;
    const int32_t all[4] = { 0, 0, (int32_t)c->scr_w, (int32_t)c->scr_h }; const VkCommandBuffer cb = nvmtl_scr_copy_in(c, all, 0);
    if (!cb) { pthread_mutex_lock(&g_tk_lock); u->k->valid = 0; pthread_mutex_unlock(&g_tk_lock); }
    return cb;
}
// At the end of the command buffer's own commands: the image as the next one expects to find it, whatever the order they were recorded in.
static void xg_tk_end(nvk_cmdbuf *c)
{
    nvmtl_tk_use *u = (nvmtl_tk_use *)c->tk; if (!u) return;
    const VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, (VkImageLayout)u->e.img.layout,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, (VkImage)u->e.img.img, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    nvmtl_hz_work(c->cb, 0); pvkCmdPipelineBarrier(c->cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    u->e.img.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
}
