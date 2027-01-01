/* xg_copy.h - copies made by a compute kernel instead of vkCmdCopyBuffer and vkCmdCopyImage. Included by nvmtl_vk.c.

   Mesa makes both of those copies by drawing, and a draw into linear memory is the slowest thing the UHD does: 1.45 ms for a
   1920x1080 picture into a window's surface, 0.38 to 0.45 ms by a kernel that writes 4 pixels at a time.

   The memory is always bound as a storage buffer, never reached by its address: Mesa gives a buffer over a surface's pages the cache
   rule of the surface (not kept in the last level cache, which the display does not read), and an address the rule of ordinary memory.

   On in every process unless xe-live says 0 (WindowServer re-reads it, the others read it once); 4096 in its second number leaves out the last two of these. NVMTL_FAST_COPY=0 to 15 (1 buffers,
   2 surfaces, 4 linear to linear, 8 tiled memory read and written as it is) for one process. */
#include "xg_copy_spv.h"
enum { XG_COPY_BUFFERS = 1, XG_COPY_SURFACES = 2, XG_COPY_LINEAR = 4, XG_COPY_RAW = 8 };
static struct { VkDescriptorSetLayout set; VkPipelineLayout layout; VkPipeline pipe[4]; int bad; } g_xgc[5];   // buffer to buffer, image to linear memory, the same with one byte a pixel, one pixel over linear memory, tiled memory to linear and back
static pthread_mutex_t g_xgc_lock = PTHREAD_MUTEX_INITIALIZER;

static int xg_copy_on(int what)
{
    static int env = -1, ws, file;   // env: what the variable asks for + 1, 0 without it
    if (!g_xgc_push || nvmtl_vk_vendor() != 0x8086) return 0;
    if (env < 0) {
        ws = getprogname() && !strcmp(getprogname(), "WindowServer"); if (!ws) file = nvmtl_xe_on_start() ? (nvmtl_xe_opt_start() & 4096u ? 3 : 15) : 0;
        const char *e = getenv("NVMTL_FAST_COPY"); env = e && e[0] >= '0' && e[0] <= '9' && atoi(e) <= 15 ? atoi(e) + 1 : 0;
    }
    return ((env ? env - 1 : ws ? (nvmtl_xe_on() ? (nvmtl_xe_opt() & 4096u ? 3 : 15) : 0) : file) & what) != 0;
}

static VkPipeline xg_copy_pipe(int image, uint32_t order)
{
    const int fill = image == 3, raw = image == 4;
    pthread_mutex_lock(&g_xgc_lock);
    __typeof__(&g_xgc[0]) k = &g_xgc[image]; VkShaderModule mod = VK_NULL_HANDLE;
    if (k->pipe[order] || k->bad) goto done;
    k->bad = 1;   // until everything below worked
    if (!k->set) {
        const VkDescriptorSetLayoutBinding b[2] = {
            { 0, image && !fill && !raw ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
        const VkDescriptorSetLayoutCreateInfo si = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL,
            VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, fill ? 1 : 2, b };
        const VkPushConstantRange push = { VK_SHADER_STAGE_COMPUTE_BIT, 0, fill ? 16 : raw ? 32 : image ? 28 : 8 };
        if (pvkCreateDescriptorSetLayout(g_dev, &si, NULL, &k->set) != VK_SUCCESS) { k->set = VK_NULL_HANDLE; goto done; }
        const VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &k->set, 1, &push };
        if (pvkCreatePipelineLayout(g_dev, &li, NULL, &k->layout) != VK_SUCCESS) { k->layout = VK_NULL_HANDLE; goto done; }
    }
    const VkShaderModuleCreateInfo sm = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, raw ? sizeof xg_copy_raw_spv : fill ? sizeof xg_fill_linear_spv : image == 2 ? sizeof xg_copy_image8_spv : image ? sizeof xg_copy_image_spv : sizeof xg_copy_buffer_spv,
                                          raw ? xg_copy_raw_spv : fill ? xg_fill_linear_spv : image == 2 ? xg_copy_image8_spv : image ? xg_copy_image_spv : xg_copy_buffer_spv };
    if (pvkCreateShaderModule(g_dev, &sm, NULL, &mod) != VK_SUCCESS) { mod = VK_NULL_HANDLE; goto done; }
    const VkSpecializationMapEntry me = { 0, 0, 4 }; const VkSpecializationInfo sp = { 1, &me, 4, &order };
    const VkPipelineShaderStageCreateInfo stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", image == 1 || raw ? &sp : NULL };
    const VkComputePipelineCreateInfo pi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0, stage, k->layout, VK_NULL_HANDLE, -1 };
    VkPipeline p = VK_NULL_HANDLE;
    if (nvmtl_create_compute_pipeline(g_dev, VK_NULL_HANDLE, &pi, NULL, &p) == VK_SUCCESS && p) { k->pipe[order] = p; k->bad = 0; }
done:
    if (mod) pvkDestroyShaderModule(g_dev, mod, NULL);
    static int said[5]; if (!said[image]) { said[image] = 1; nvlog_raw("copy by kernel: %s %s", raw ? "tiled memory" : fill ? "one colour over linear memory" : image == 2 ? "image of bytes to linear memory" : image ? "image to linear memory" : "buffer to buffer", k->bad ? "FAILED, back to Vulkan's copies" : "ready"); }
    VkPipeline out = k->pipe[order];
    pthread_mutex_unlock(&g_xgc_lock);
    return out;
}

// 1 when recorded. The caller puts the barriers around it, the same as for vkCmdCopyBuffer. Not for ranges that overlap.
static int xg_copy_buffer(nvk_cmdbuf *c, nvk_buffer *s, size_t so, nvk_buffer *d, size_t dof, size_t n)
{
    if (n < 4096 || (n & 3) || ((so | dof) & 15) || c->in_rp || !xg_copy_on(XG_COPY_BUFFERS)) return 0;
    const uint64_t sa = nvmtl_vk_buffer_address(s) + so, da = nvmtl_vk_buffer_address(d) + dof;
    if (sa < da + n && da < sa + n) return 0;
    const VkPipeline p = xg_copy_pipe(0, 0); if (!p) return 0;
    pvkCmdBindPipeline(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    for (size_t at = 0; at < n; ) {
        const size_t m = MIN(n - at, (size_t)32 << 20);   // a dispatch takes 65535 groups of 1 KB
        const VkDescriptorBufferInfo bi[2] = { { (VkBuffer)s->buf, so + at, m }, { (VkBuffer)d->buf, dof + at, m } };
        const VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi[0], NULL };
        VkWriteDescriptorSet ww[2] = { w, w }; ww[1].dstBinding = 1; ww[1].pBufferInfo = &bi[1];
        const uint32_t pc[2] = { (uint32_t)(m / 16), (uint32_t)(m % 16 / 4) };
        g_xgc_push(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_xgc[0].layout, 0, 2, ww);
        pvkCmdPushConstants(c->cb, g_xgc[0].layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        pvkCmdDispatch(c->cb, (pc[0] + (pc[1] != 0) + 63) / 64, 1, 1);
        at += m;
    }
    return 1;
}

static int xg_copy_order(uint32_t fmt)
{
    return fmt == VK_FORMAT_B8G8R8A8_UNORM ? 0 : fmt == VK_FORMAT_R8G8B8A8_UNORM ? 1 : fmt == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 2 : fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 3 : -1;
}
// Linear memory seen as 32-bit pixels: a surface's pages, or a buffer's.
typedef struct { void *buf; size_t off; uint32_t pitch, w, h, fmt; } xg_lin;
static xg_lin xg_lin_image(const nvk_image *i) { return (xg_lin){ i->linear ? i->lin_buf : NULL, i->lin_off, i->lin_pitch, i->w, i->h, i->fmt }; }
// Whether the kernel can write the rectangle r (x0 y0 x1 y1) of that memory from a tiled image. Smaller ones are not worth its start.
static int xg_copy_can(const nvk_image *from, xg_lin to, const int32_t r[4])
{
    return from->plain && from->fmt == to.fmt && xg_copy_order(to.fmt) >= 0 && to.buf && !((to.off | to.pitch) & 15)
        && (int64_t)(r[2] - r[0]) * (r[3] - r[1]) >= 200 * 150 && xg_copy_on(XG_COPY_SURFACES) && xg_copy_pipe(1, (uint32_t)xg_copy_order(to.fmt));
}
// The same for one byte a pixel, asked only for the stand-in of a window (nvmtl_scr_copy_back).
static int xg_copy_can8(const nvk_image *from, xg_lin to, const int32_t r[4])
{
    return from->plain && from->fmt == VK_FORMAT_R8_UNORM && to.fmt == VK_FORMAT_R8_UNORM && to.buf && !((to.off | to.pitch) & 15)
        && (int64_t)(r[2] - r[0]) * (r[3] - r[1]) >= 200 * 150 && xg_copy_on(XG_COPY_SURFACES) && xg_copy_pipe(2, 0);
}
// The memory of an image made with t_img_raw (raw_buf), without the sampler. in: linear to tiled, else tiled to linear. The caller's barriers
// around it. By the plain calls and not the wrappers of nvmtl_hazard.h: the copy in goes into a command buffer of its own.
static int xg_raw_can(const nvk_image *i) { return i->raw_buf && xg_copy_on(XG_COPY_RAW); }
static void xg_raw_run(VkCommandBuffer cb, VkDescriptorBufferInfo from, VkDescriptorBufferInfo to, const int32_t r[4], uint32_t pitch, uint32_t tiles, int32_t dx, int32_t dy, uint32_t way)
{
    const VkWriteDescriptorSet s[2] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &from, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &to, NULL } };
    const struct { int32_t r[4]; uint32_t pitch, tiles; int32_t d[2]; } pc = { { r[0], r[1], r[2], r[3] }, pitch, tiles, { dx, dy } };
    (pvkCmdBindPipeline)(cb, VK_PIPELINE_BIND_POINT_COMPUTE, xg_copy_pipe(4, way));
    g_xgc_push(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_xgc[4].layout, 0, 2, s);
    (pvkCmdPushConstants)(cb, g_xgc[4].layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    (pvkCmdDispatch)(cb, (uint32_t)((r[2] + 15) / 16 - r[0] / 16), (uint32_t)(r[3] - r[1] + 15) / 16, 1);
}
static VkDescriptorBufferInfo xg_lin_range(void *buf, size_t off, uint32_t pitch, uint32_t w, uint32_t h)
{ return (VkDescriptorBufferInfo){ (VkBuffer)buf, off, (VkDeviceSize)pitch * (h - 1) + (((VkDeviceSize)w * 4 + 15) & ~15ull) }; }
static void xg_raw_copy(VkCommandBuffer cb, const nvk_image *i, void *buf, size_t off, uint32_t pitch, uint32_t w, uint32_t h, const int32_t r[4], int in)
{
    const VkDescriptorBufferInfo lin = xg_lin_range(buf, off, pitch, w, h), til = { (VkBuffer)i->raw_buf, 0, VK_WHOLE_SIZE };
    xg_raw_run(cb, in ? lin : til, in ? til : lin, r, pitch / 16, i->raw_tiles, 0, 0, in != 0);
}
// Linear to linear: both with whole 16 bytes a row, and the columns apart by whole 16 bytes.
static int xg_lin_can(const nvk_image *i, xg_lin to, const int32_t r[4], int32_t dx)
{
    return i->linear && i->lin_buf && i->bpp == 4 && i->fmt == to.fmt && xg_copy_order(to.fmt) >= 0 && to.buf && !((i->lin_off | i->lin_pitch | to.off | to.pitch) & 15) && !(dx & 3)
        && (int64_t)(r[2] - r[0]) * (r[3] - r[1]) >= 200 * 150 && xg_copy_on(XG_COPY_LINEAR) && xg_copy_pipe(4, 2);
}
// Records it: from in SHADER_READ_ONLY_OPTIMAL, the caller's barriers around it (compute stage, shader read and shader write). The pixel
// x, y of the memory comes from x + dx, y + dy of the image.
static void xg_copy_image(nvk_cmdbuf *c, const nvk_image *from, xg_lin to, const int32_t r[4], int32_t dx, int32_t dy)
{
    if (to.fmt != VK_FORMAT_R8_UNORM && !dx && !dy && xg_raw_can(from) && xg_copy_pipe(4, 0)) { nvmtl_hz_work(c->cb, 1); xg_raw_copy(c->cb, from, to.buf, to.off, to.pitch, to.w, to.h, r, 0); return; }
    if (xg_lin_can(from, to, r, dx)) { nvmtl_hz_work(c->cb, 1);
        xg_raw_run(c->cb, xg_lin_range(from->lin_buf, from->lin_off, from->lin_pitch, from->w, from->h), xg_lin_range(to.buf, to.off, to.pitch, to.w, to.h), r, to.pitch / 16, from->lin_pitch / 16, dx / 4, dy, 2); return; }
    const int one = to.fmt == VK_FORMAT_R8_UNORM, k = one ? 2 : 1, n = one ? 16 : 4;   // pixels a thread
    const VkDescriptorImageInfo ii = { VK_NULL_HANDLE, (VkImageView)from->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    const VkDescriptorBufferInfo bi = { (VkBuffer)to.buf, to.off, (VkDeviceSize)to.pitch * (to.h - 1) + (one ? (VkDeviceSize)((to.w + 15) & ~15u) : (VkDeviceSize)to.w * 4) };
    const VkWriteDescriptorSet w[2] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL } };
    const struct { int32_t r[4], d[2]; uint32_t pitch; } pc = { { r[0], r[1], r[2], r[3] }, { dx, dy }, to.pitch / 16 };
    pvkCmdBindPipeline(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, xg_copy_pipe(k, one ? 0 : (uint32_t)xg_copy_order(to.fmt)));
    g_xgc_push(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_xgc[k].layout, 0, 2, w);
    pvkCmdPushConstants(c->cb, g_xgc[k].layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    pvkCmdDispatch(c->cb, (uint32_t)((r[2] + n - 1) / n - r[0] / n + 7) / 8, (uint32_t)(r[3] - r[1] + 7) / 8, 1);
}
// A surface cleared whole and not drawn: one pixel over all of it. vkCmdClearColorImage writes linear memory a pixel a clock, 2.84 ms for 2560x1600; this 0.4.
// NVMTL_FAST_CLEAR=0 (one process) or 1024 in the second number of xe-live: as before.
static int xg_fill_on(void)
{
    static int env = -1; if (env < 0) { const char *e = getenv("NVMTL_FAST_CLEAR"); env = !(e && e[0] == '0') && !(nvmtl_xe_opt_start() & 1024u); }
    return env && xg_copy_on(XG_COPY_SURFACES);
}
static int xg_fill_can(const nvk_image *i)
{
    return i->linear && !i->lin_a8 && i->lin_buf && i->bpp == 4 && i->mips <= 1 && i->layers <= 1 && i->samples <= 1 && i->mtl_type == 2 && nvmtl_plain8(i->fmt)
        && !((i->lin_off | i->lin_pitch) & 15) && (uint64_t)i->w * i->h >= 200u * 150u && xg_fill_on() && xg_copy_pipe(3, 0);
}
static void xg_fill_image(nvk_cmdbuf *c, const nvk_image *i, uint32_t v)   // the caller's barriers around it: compute stage, shader write
{
    const VkDescriptorBufferInfo bi = { (VkBuffer)i->lin_buf, i->lin_off, (VkDeviceSize)i->lin_pitch * (i->h - 1) + (VkDeviceSize)i->w * 4 };
    const VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    const uint32_t pc[4] = { i->w, i->h, i->lin_pitch / 16, v };
    pvkCmdBindPipeline(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, xg_copy_pipe(3, 0));
    g_xgc_push(c->cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_xgc[3].layout, 0, 1, &w);
    pvkCmdPushConstants(c->cb, g_xgc[3].layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    pvkCmdDispatch(c->cb, (i->w + 31) / 32, (i->h + 7) / 8, 1);
}
