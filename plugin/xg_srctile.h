// xg_srctile.h - a window read at another size is read from a tiled copy (<wtl>). Included by nvmtl_vk.c.
//
// IOSurfaces are linear here. A UHD reads one point for point as fast as a tiled image (2.9 ms for 3840x2160 against 2.5), but the moment it is
// drawn at any other size, 3808x2147 or 1200x800, all of it costs 8 to 9 ms and a tiled image 0.6 to 2.7. Every frame of going in and out of full
// screen, of Mission Control and of a window that zooms draws a whole window that way. Here such a draw reads a tiled copy of the window, made
// ahead of the command buffer (2.3 ms for 3840x2160) and kept for the next frames while the window does not change.
//
// Right or slow, never old:
//  - only the draw decides to use the copy; whether what it holds is still the window's content is looked at when the command buffer is submitted,
//    under the lock that orders the submissions, after WindowServer waited for the app's GPU work (xg_readerwait.h). If it is not, or is not known,
//    it is copied again, by a command buffer that goes ahead of this one;
//  - what tells the content: the surface's seed (every CPU lock for writing moves it), the mark this driver leaves in the app's commits (nvmtl_busy_tag)
//    and the other GPU's (nvmtl_vram_gen). A copy made while the mark said "still being drawn", or of a window with no mark, is for that command buffer alone;
//  - a surface this process writes: its copies stop being valid before and after that submission (nvmtl_vk_src_wrote);
//  - and no copy is kept longer than XG_SRC_AGE, whatever the marks say.
// WindowServer only, unless xe-live says 0 or the second number has 1048576. NVMTL_SRC_TILED=0 or 1 for one process.
#include <IOSurface/IOSurface.h>
enum { XG_SRC_MAX = 8, XG_SRC_CB = sizeof ((nvk_cmdbuf *)0)->src / sizeof ((nvk_cmdbuf *)0)->src[0] };   // copies, and those one command buffer may read
#define XG_SRC_BYTES (192ull << 20)                    // memory of all of them
#define XG_SRC_AGE   (250ull * 1000 * 1000)
#define XG_SRC_IDLE  (2000ull * 1000 * 1000)           // unused for this long, it goes
typedef struct nvmtl_src_entry { nvk_image img; IOSurfaceRef surf; uint32_t plane, making; int busy; uint64_t used, copied, stamp[4]; uint8_t valid; } nvmtl_src_entry;
static nvmtl_src_entry g_src[XG_SRC_MAX]; static pthread_mutex_t g_src_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t g_src_stat[5];                 // draws from a copy, command buffers with one, copies made, draws with no room, kpx copied
int nvmtl_src_stamp(IOSurfaceRef s, uint32_t plane, uint64_t out[4]);   // NVMTLDevice.m: 0 while somebody is still drawing it

int nvmtl_vk_src_on(void)
{
    static int env = -2, ws;
    if (env == -2) { ws = getprogname() && !strcmp(getprogname(), "WindowServer"); const char *e = getenv("NVMTL_SRC_TILED"); env = e && *e ? e[0] == '1' : -1; }
    return nvmtl_vk_vendor() == 0x8086 && nvmtl_hz_mode() <= 0 && (env >= 0 ? env : ws && nvmtl_xe_on() && !(nvmtl_xe_opt() & 1048576u));
}
static uint64_t nvmtl_src_bytes(const nvk_image *i) { return i->img ? (i->alloc ? i->alloc : 4ull * i->w * i->h) : 0; }
static void nvmtl_src_say(int force)
{
    const uint64_t n = atomic_load(&g_src_stat[1]); if (!force && n != 1 && n != 64 && (n & 1023)) return;
    nvlog_raw("window at another size: %llu draws from a tiled copy in %llu command buffers, %llu copies (%llu Mpx), %llu draws with no room for one", (unsigned long long)atomic_load(&g_src_stat[0]),
        (unsigned long long)n, (unsigned long long)atomic_load(&g_src_stat[2]), (unsigned long long)(atomic_load(&g_src_stat[4]) / 1000), (unsigned long long)atomic_load(&g_src_stat[3]));
}
// The images nobody used for a while, and what a new one of `need` bytes takes the place of. Under the lock; the caller destroys what comes out.
static unsigned nvmtl_src_sweep(uint64_t now, uint64_t need, nvk_image out[XG_SRC_MAX], CFTypeRef gone[XG_SRC_MAX])
{
    unsigned n = 0; uint64_t sum = need; int left = 0;
    for (int i = 0; i < XG_SRC_MAX; i++) { sum += nvmtl_src_bytes(&g_src[i].img); left += !g_src[i].img.img && !g_src[i].making; }
    for (;;) {
        nvmtl_src_entry *o = NULL;
        for (int i = 0; i < XG_SRC_MAX; i++) { nvmtl_src_entry *g = &g_src[i]; if (g->img.img && !g->busy && !g->making && (!o || g->used < o->used)) o = g; }
        if (!o || !(now - o->used > XG_SRC_IDLE || (need && (sum > XG_SRC_BYTES || !left)))) return n;
        sum -= nvmtl_src_bytes(&o->img); left++; out[n] = o->img; gone[n++] = o->surf; memset(o, 0, sizeof *o);
    }
}
static void nvmtl_src_drop(nvk_image *im, CFTypeRef *gone, unsigned n)
{ for (unsigned i = 0; i < n; i++) { nvmtl_vk_image_destroy(&im[i]); if (gone[i]) CFRelease(gone[i]); } }

// A draw of the open pass reads all of the linear image i, the pages of s, at another size: the image to read instead, or NULL.
nvk_image *nvmtl_vk_src_get(nvk_cmdbuf *c, nvk_image *i, void *surf, uint32_t plane)
{
    const IOSurfaceRef s = (IOSurfaceRef)surf;
    for (unsigned k = 0; k < c->nsrc; k++) { nvmtl_src_entry *e = c->src[k].e; if (e->surf == s && e->plane == plane && e->img.fmt == i->fmt) { atomic_fetch_add(&g_src_stat[0], 1); return &e->img; } }
    if (c->nsrc >= XG_SRC_CB || !i->linear || i->bpp != 4 || xg_copy_order(i->fmt) < 0) return NULL;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); nvk_image old[XG_SRC_MAX]; CFTypeRef gone[XG_SRC_MAX]; unsigned nold = 0; nvmtl_src_entry *e = NULL, *room = NULL; int make = 0;
    pthread_mutex_lock(&g_src_lock);
    for (int k = 0; k < XG_SRC_MAX; k++) { nvmtl_src_entry *g = &g_src[k]; if (g->img.img && g->surf == s && g->plane == plane && g->img.fmt == i->fmt && g->img.w == i->w && g->img.h == i->h) { e = g; break; } }
    for (int k = 0; k < XG_SRC_MAX && !e; k++) {      // the image of a window of the same size that nobody reads now
        nvmtl_src_entry *g = &g_src[k]; if (g->img.img && !g->busy && !g->making && g->img.fmt == i->fmt && g->img.w == i->w && g->img.h == i->h && now - g->used > 100000000ull && (!room || g->used < room->used)) room = g; }
    if (!e && room) { gone[0] = room->surf; room->surf = (IOSurfaceRef)CFRetain(s); room->plane = plane; room->valid = 0; e = room; room = NULL; old[0] = (nvk_image){ 0 }; nold = 1; }
    if (!e) {
        nold = nvmtl_src_sweep(now, 4ull * i->w * i->h, old, gone);
        uint64_t sum = 4ull * i->w * i->h; for (int k = 0; k < XG_SRC_MAX; k++) { sum += nvmtl_src_bytes(&g_src[k].img); if (!g_src[k].img.img && !g_src[k].making && !room) room = &g_src[k]; }
        if (sum > XG_SRC_BYTES) room = NULL;
        if (room) { memset(room, 0, sizeof *room); room->making = 1; make = 1; }
    }
    if (e) { e->busy++; e->used = now; }
    pthread_mutex_unlock(&g_src_lock);
    for (unsigned k = 0; k < nold; k++) { if (old[k].img) nvmtl_vk_image_destroy(&old[k]); if (gone[k]) CFRelease(gone[k]); }
    if (make) {
        nvk_image img; memset(&img, 0, sizeof img); const uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        t_img_one_fmt = nvmtl_one_fmt_on() && nvmtl_plain8(i->fmt); const int bad = nvmtl_vk_image_create_typed(i->w, i->h, i->fmt, i->bpp, 0, 1, 0, 2, 1, &img); t_img_one_fmt = 0;
        const uint64_t t1 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); static int said; if (said++ < 12) nvlog_raw("window at another size: tiled copy of %ux%u %s, %llu us", i->w, i->h, bad ? "FAILED" : "made", (unsigned long long)(t1 - t0) / 1000);
        pthread_mutex_lock(&g_src_lock);
        room->making = 0; if (!bad) { room->img = img; room->surf = (IOSurfaceRef)CFRetain(s); room->plane = plane; room->busy = 1; room->used = now; e = room; }
        pthread_mutex_unlock(&g_src_lock);
    }
    if (!e) { atomic_fetch_add(&g_src_stat[3], 1); return NULL; }
    if (!c->src_pre) {
        VkCommandBuffer cb = VK_NULL_HANDLE; const VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, (VkCommandPool)c->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
        if (nvmtl_opaque_AllocateCommandBuffers(g_dev, &ai, &cb) != VK_SUCCESS) { pthread_mutex_lock(&g_src_lock); e->busy--; pthread_mutex_unlock(&g_src_lock); return NULL; }
        c->src_pre = (void *)cb;
    }
    c->src[c->nsrc].e = e; c->src[c->nsrc++].from = i; atomic_fetch_add(&g_src_stat[0], 1);
    return &e->img;
}
// Whether a copy of it is at hand: then even a small draw may use it.
int nvmtl_vk_src_has(void *s)
{
    int y = 0; const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    pthread_mutex_lock(&g_src_lock); for (int k = 0; k < XG_SRC_MAX; k++) y |= g_src[k].img.img && (void *)g_src[k].surf == (void *)s && g_src[k].valid && now - g_src[k].copied < XG_SRC_AGE; pthread_mutex_unlock(&g_src_lock);
    return y;
}
void nvmtl_vk_src_wrote(void *s)   // this process writes it: called before and after that submission
{
    pthread_mutex_lock(&g_src_lock); for (int k = 0; k < XG_SRC_MAX; k++) if ((void *)g_src[k].surf == (void *)s) g_src[k].valid = 0; pthread_mutex_unlock(&g_src_lock);
}
// Under the lock of the submissions: the copies this command buffer reads that no longer hold what the window has, made again in a command buffer that goes ahead.
static VkCommandBuffer nvmtl_src_submit(nvk_cmdbuf *c)
{
    if (!c->nsrc) return VK_NULL_HANDLE;
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); unsigned todo[XG_SRC_CB], n = 0;
    pthread_mutex_lock(&g_src_lock);
    for (unsigned k = 0; k < c->nsrc; k++) {
        nvmtl_src_entry *e = c->src[k].e; uint64_t t[4]; const int still = nvmtl_src_stamp(e->surf, e->plane, t);
        e->used = now;
        if (e->valid && still && !memcmp(t, e->stamp, sizeof t) && now - e->copied < XG_SRC_AGE) continue;
        memcpy(e->stamp, t, sizeof t); e->copied = now; e->valid = still != 0; todo[n++] = k;
    }
    pthread_mutex_unlock(&g_src_lock);
    atomic_fetch_add(&g_src_stat[1], 1);
    if (!n) { nvmtl_src_say(0); return VK_NULL_HANDLE; }
    VkCommandBuffer cb = (VkCommandBuffer)c->src_pre; const VkImageSubresourceRange r = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    const VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    int ok = pvkBeginCommandBuffer(cb, &bi) == VK_SUCCESS;
    if (ok && c->timing_pool && !c->scr_ts) {   // the GPU's time of this command buffer starts here
        pvkCmdResetQueryPool(cb, (VkQueryPool)c->timing_pool, 2, 1); pvkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, (VkQueryPool)c->timing_pool, 2); c->scr_ts = 1;
    }
    for (unsigned k = 0; ok && k < n; k++) {
        nvk_image *f = c->src[todo[k]].from, *t = &c->src[todo[k]].e->img;
        const VkImageMemoryBarrier pre[2] = {
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, (VkImage)f->img, r },
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, (VkImage)t->img, r } };
        (pvkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, pre);
        const VkImageCopy rg = { { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { t->w, t->h, 1 } };
        (pvkCmdCopyImage)(cb, (VkImage)f->img, VK_IMAGE_LAYOUT_GENERAL, (VkImage)t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
        const VkImageMemoryBarrier post = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, (VkImage)t->img, r };
        (pvkCmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &post);
        t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; atomic_fetch_add(&g_src_stat[2], 1); atomic_fetch_add(&g_src_stat[4], (uint64_t)t->w * t->h / 1000);
    }
    ok = ok && pvkEndCommandBuffer(cb) == VK_SUCCESS; nvmtl_src_say(0);
    if (!ok) { nvlog("window at another size: the copies could not be recorded - this frame has old pixels");
        pthread_mutex_lock(&g_src_lock); for (unsigned k = 0; k < n; k++) c->src[todo[k]].e->valid = 0; pthread_mutex_unlock(&g_src_lock); return VK_NULL_HANDLE; }
    return cb;
}
static void nvmtl_src_release(nvk_cmdbuf *c)   // the command buffer completed, or never went
{
    if (!c->nsrc) return;
    nvk_image old[XG_SRC_MAX]; CFTypeRef gone[XG_SRC_MAX]; unsigned n;
    pthread_mutex_lock(&g_src_lock);
    for (unsigned k = 0; k < c->nsrc; k++) c->src[k].e->busy--;
    n = nvmtl_src_sweep(clock_gettime_nsec_np(CLOCK_UPTIME_RAW), 0, old, gone); c->nsrc = 0;
    pthread_mutex_unlock(&g_src_lock);
    nvmtl_src_drop(old, gone, n);
}
