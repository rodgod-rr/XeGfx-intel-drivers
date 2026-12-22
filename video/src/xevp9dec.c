// xevp9dec.c: VP9 on the Intel video engine through Vulkan Video (see xevp9dec.h). The Vulkan setup follows
// xeh264dec.c; the session has no parameters object (VP9 has no parameter sets).
#include "xevp9dec.h"
#include "xehost.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define XE_VK_FUNCS(X) \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceVideoCapabilitiesKHR) X(vkGetPhysicalDeviceVideoFormatPropertiesKHR) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr) X(vkDestroyInstance)
#define XE_VK_DFUNCS(X) \
    X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkQueueSubmit) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateBuffer) \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) \
    X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) X(vkCreateVideoSessionKHR) \
    X(vkGetVideoSessionMemoryRequirementsKHR) X(vkBindVideoSessionMemoryKHR) X(vkCmdBeginVideoCodingKHR) \
    X(vkCmdEndVideoCodingKHR) X(vkCmdControlVideoCodingKHR) X(vkCmdDecodeVideoKHR) X(vkCmdPipelineBarrier2) \
    X(vkCmdCopyImageToBuffer) X(vkDeviceWaitIdle) X(vkDestroyDevice)

struct XeVp9Vk {
    void *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define X(f) PFN_##f f;
    XE_VK_FUNCS(X) XE_VK_DFUNCS(X)
#undef X
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev;
    uint32_t qfDec, qfXfer; VkQueue qDec, qXfer;
    VkCommandPool poolDec, poolXfer; VkCommandBuffer cbDec, cbXfer; VkFence fence;
    VkVideoDecodeVP9ProfileInfoKHR vp9prof; VkVideoProfileInfoKHR prof; VkVideoProfileListInfoKHR profList;
    VkVideoSessionKHR session; bool reset_done;
    VkFormat fmt; VkExtent2D maxExt; unsigned bps;   // bytes per sample: 1 (NV12) or 2 (P010)
    VkDeviceSize bsAlign, bsSizeAlign;
    VkBuffer bs; VkDeviceMemory bsMem; uint8_t *bsCpu; VkDeviceSize bsSize;
    VkImage img[XEVP9_SURFACES]; VkImageView view[XEVP9_SURFACES]; VkImageLayout layout[XEVP9_SURFACES];
    VkBuffer rd; VkDeviceMemory rdMem; uint8_t *rdCpu; VkDeviceSize rdSize;
    XeHost host;   // copies straight into the client's surface
    VkExtent2D coded[XEVP9_SURFACES];
};

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
void (*xevp9dec_log)(const char *msg);
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xevp9dec_log) xevp9dec_log(e_); else fprintf(stderr, "xevp9dec: %s\n", e_); } while (0)
#define VKCHK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { XERR("%s = %d (line %d)", #x, r_, __LINE__); return -1; } } while (0)

static int mem_type(XeVp9Vk *v, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp; v->vkGetPhysicalDeviceMemoryProperties(v->pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}
static int alloc_bind_buffer(XeVp9Vk *v, VkBuffer b, VkDeviceMemory *m, uint8_t **cpu)
{
    VkMemoryRequirements r; v->vkGetBufferMemoryRequirements(v->dev, b, &r);
    int t = mem_type(v, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (t < 0) { XERR("no host-visible memory"); return -1; }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, (uint32_t)t };
    VKCHK(v->vkAllocateMemory(v->dev, &ai, NULL, m));
    VKCHK(v->vkBindBufferMemory(v->dev, b, *m, 0));
    VKCHK(v->vkMapMemory(v->dev, *m, 0, VK_WHOLE_SIZE, 0, (void **)cpu));
    return 0;
}

static int vk_open(XeVp9Vk *v, int profile, unsigned maxW, unsigned maxH)
{
    const char *dbg = getenv("ANV_DEBUG");   // ANV keeps its video queue behind a debug flag
    if (!dbg || !strstr(dbg, "video-decode")) {
        char b[256]; snprintf(b, sizeof b, "%s%svideo-decode", dbg ? dbg : "", dbg && *dbg ? "," : "");
        setenv("ANV_DEBUG", b, 1);
    }
    if (!getenv("VK_ICD_FILENAMES") && !getenv("VK_DRIVER_FILES")) setenv("VK_ICD_FILENAMES", "/Library/GPUBundles/nvmtl-xe/intel_icd.json", 1);
    const char *lp = getenv("XEVIDEO_VULKAN") ? getenv("XEVIDEO_VULKAN") : "/Library/GPUBundles/nvmtl-xe/libvulkan.dylib";
    if (!(v->lib = dlopen(lp, RTLD_NOW | RTLD_LOCAL))) { XERR("%s", dlerror()); return -1; }
    v->gipa = (PFN_vkGetInstanceProcAddr)dlsym(v->lib, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance ci = (PFN_vkCreateInstance)v->gipa(NULL, "vkCreateInstance");
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "xevp9dec", 1, NULL, 0, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 0, NULL };
    VkResult cr = ci ? ci(&ic, NULL, &v->inst) : VK_ERROR_INITIALIZATION_FAILED;
    if (cr != VK_SUCCESS && !getenv("XEVIDEO_VULKAN")) {
        // the loader found no driver (Safari's WebKit.GPU does not honour VK_ICD_FILENAMES): open the driver itself
        void *icd = dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib", RTLD_NOW | RTLD_LOCAL);
        PFN_vkGetInstanceProcAddr g = icd ? (PFN_vkGetInstanceProcAddr)dlsym(icd, "vk_icdGetInstanceProcAddr") : NULL;
        if (g && (ci = (PFN_vkCreateInstance)g(NULL, "vkCreateInstance")) && ci(&ic, NULL, &v->inst) == VK_SUCCESS) {
            v->gipa = g; cr = VK_SUCCESS;
        }
    }
    VKCHK(cr);
#define X(f) if (!(v->f = (PFN_##f)v->gipa(v->inst, #f))) { XERR("no %s", #f); return -1; }
    XE_VK_FUNCS(X)
#undef X
    uint32_t n = 4; VkPhysicalDevice pds[4];
    VKCHK(v->vkEnumeratePhysicalDevices(v->inst, &n, pds) < 0 ? VK_ERROR_INITIALIZATION_FAILED : VK_SUCCESS);
    if (!n) { XERR("no Vulkan device"); return -1; }
    v->pd = pds[0];
    uint32_t qn = 16; VkQueueFamilyProperties qf[16]; v->vkGetPhysicalDeviceQueueFamilyProperties(v->pd, &qn, qf);
    v->qfDec = v->qfXfer = UINT32_MAX;
    for (uint32_t i = 0; i < qn; i++) {
        if ((qf[i].queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) && v->qfDec == UINT32_MAX) v->qfDec = i;
        if ((qf[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT)) && v->qfXfer == UINT32_MAX) v->qfXfer = i;
    }
    if (v->qfDec == UINT32_MAX) { XERR("the device has no video decode queue"); return -1; }

    const bool ten = profile == 2;
    v->bps = ten ? 2 : 1;
    v->vp9prof = (VkVideoDecodeVP9ProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_PROFILE_INFO_KHR, NULL,
        ten ? STD_VIDEO_VP9_PROFILE_2 : STD_VIDEO_VP9_PROFILE_0 };
    const VkVideoComponentBitDepthFlagBitsKHR depth = ten ? VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
    v->prof = (VkVideoProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, &v->vp9prof,
        VK_VIDEO_CODEC_OPERATION_DECODE_VP9_BIT_KHR, VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, depth, depth };
    v->profList = (VkVideoProfileListInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &v->prof };
    VkVideoDecodeVP9CapabilitiesKHR vp9caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR deccaps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &vp9caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &deccaps };
    VKCHK(v->vkGetPhysicalDeviceVideoCapabilitiesKHR(v->pd, &v->prof, &caps));
    if (!(deccaps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR)) {
        XERR("the device needs separate output pictures (not written yet)"); return -1;
    }
    if (caps.maxDpbSlots < XEVP9_SURFACES) { XERR("the device has %u DPB slots, %u needed", caps.maxDpbSlots, XEVP9_SURFACES); return -1; }
    v->bsAlign = caps.minBitstreamBufferOffsetAlignment; v->bsSizeAlign = caps.minBitstreamBufferSizeAlignment;
    const unsigned gw = caps.pictureAccessGranularity.width ? caps.pictureAccessGranularity.width : 8;
    const unsigned gh = caps.pictureAccessGranularity.height ? caps.pictureAccessGranularity.height : 8;
    v->maxExt = (VkExtent2D){ (maxW + gw - 1) / gw * gw, (maxH + gh - 1) / gh * gh };
    if (v->maxExt.width > caps.maxCodedExtent.width || v->maxExt.height > caps.maxCodedExtent.height) {
        XERR("%ux%u is larger than the device's %ux%u", v->maxExt.width, v->maxExt.height,
             caps.maxCodedExtent.width, caps.maxCodedExtent.height); return -1;
    }
    VkPhysicalDeviceVideoFormatInfoKHR fi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR, &v->profList,
        VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR | VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR };
    uint32_t fn = 8; VkVideoFormatPropertiesKHR fp[8];
    for (uint32_t i = 0; i < 8; i++) fp[i] = (VkVideoFormatPropertiesKHR){ VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR };
    VKCHK(v->vkGetPhysicalDeviceVideoFormatPropertiesKHR(v->pd, &fi, &fn, fp));
    const VkFormat want = ten ? VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16 : VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    v->fmt = VK_FORMAT_UNDEFINED;
    for (uint32_t i = 0; i < fn; i++) if (fp[i].format == want) v->fmt = want;
    if (v->fmt == VK_FORMAT_UNDEFINED) { XERR("no %s decode picture format", ten ? "P010" : "NV12"); return -1; }

    const float pr = 1.0f;
    VkDeviceQueueCreateInfo qci[2] = {
        { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfDec, 1, &pr },
        { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfXfer, 1, &pr } };
    const bool direct = xehost_wanted(v->gipa, v->inst, v->pd);
    const char *ext[] = { "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_vp9", "VK_EXT_external_memory_host" };
    VkPhysicalDeviceVideoDecodeVP9FeaturesKHR fvp9 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_DECODE_VP9_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &fvp9 };
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f13 };
    f11.samplerYcbcrConversion = VK_TRUE;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f11, 0, v->qfXfer == v->qfDec ? 1u : 2u, qci, 0, NULL, direct ? 4u : 3u, ext, NULL };
    VKCHK(v->vkCreateDevice(v->pd, &dci, NULL, &v->dev));
    if (direct) xehost_open(&v->host, v->gipa, v->inst, v->pd, v->dev);
#define X(f) if (!(v->f = (PFN_##f)v->vkGetDeviceProcAddr(v->dev, #f))) { XERR("no %s", #f); return -1; }
    XE_VK_DFUNCS(X)
#undef X
    v->vkGetDeviceQueue(v->dev, v->qfDec, 0, &v->qDec);
    v->vkGetDeviceQueue(v->dev, v->qfXfer, 0, &v->qXfer);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, v->qfDec };
    VKCHK(v->vkCreateCommandPool(v->dev, &pci, NULL, &v->poolDec));
    pci.queueFamilyIndex = v->qfXfer;
    VKCHK(v->vkCreateCommandPool(v->dev, &pci, NULL, &v->poolXfer));
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, v->poolDec, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VKCHK(v->vkAllocateCommandBuffers(v->dev, &cai, &v->cbDec));
    cai.commandPool = v->poolXfer;
    VKCHK(v->vkAllocateCommandBuffers(v->dev, &cai, &v->cbXfer));
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VKCHK(v->vkCreateFence(v->dev, &fci, NULL, &v->fence));

    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, v->qfDec, 0, &v->prof,
        v->fmt, v->maxExt, v->fmt, XEVP9_SURFACES, 3, &caps.stdHeaderVersion };
    VKCHK(v->vkCreateVideoSessionKHR(v->dev, &sci, NULL, &v->session));
    uint32_t mn = 0; v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, NULL);
    VkVideoSessionMemoryRequirementsKHR mr[32]; if (mn > 32) mn = 32;
    for (uint32_t i = 0; i < mn; i++) mr[i] = (VkVideoSessionMemoryRequirementsKHR){ VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR };
    v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, mr);
    VkBindVideoSessionMemoryInfoKHR bi[32];
    for (uint32_t i = 0; i < mn; i++) {
        int t = mem_type(v, mr[i].memoryRequirements.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr[i].memoryRequirements.size, (uint32_t)t };
        VkDeviceMemory m; VKCHK(v->vkAllocateMemory(v->dev, &mai, NULL, &m));
        bi[i] = (VkBindVideoSessionMemoryInfoKHR){ VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR, NULL, mr[i].memoryBindIndex, m, 0, mr[i].memoryRequirements.size };
    }
    if (mn) VKCHK(v->vkBindVideoSessionMemoryKHR(v->dev, v->session, mn, bi));

    const uint32_t fams[2] = { v->qfDec, v->qfXfer };
    for (int i = 0; i < XEVP9_SURFACES; i++) {
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &v->profList, 0, VK_IMAGE_TYPE_2D, v->fmt,
            { v->maxExt.width, v->maxExt.height, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR | VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            v->qfXfer == v->qfDec ? VK_SHARING_MODE_EXCLUSIVE : VK_SHARING_MODE_CONCURRENT, v->qfXfer == v->qfDec ? 0u : 2u, fams,
            VK_IMAGE_LAYOUT_UNDEFINED };
        VKCHK(v->vkCreateImage(v->dev, &ici, NULL, &v->img[i]));
        VkMemoryRequirements r; v->vkGetImageMemoryRequirements(v->dev, v->img[i], &r);
        int t = mem_type(v, r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (t < 0) t = mem_type(v, r.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, (uint32_t)t };
        VkDeviceMemory m; VKCHK(v->vkAllocateMemory(v->dev, &mai, NULL, &m));
        VKCHK(v->vkBindImageMemory(v->dev, v->img[i], m, 0));
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, v->img[i], VK_IMAGE_VIEW_TYPE_2D, v->fmt,
            { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VKCHK(v->vkCreateImageView(v->dev, &vci, NULL, &v->view[i]));
        v->layout[i] = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    v->bsSize = 8u << 20;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &v->profList, 0, v->bsSize,
        VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    VKCHK(v->vkCreateBuffer(v->dev, &bci, NULL, &v->bs));
    if (alloc_bind_buffer(v, v->bs, &v->bsMem, &v->bsCpu)) return -1;
    v->rdSize = (VkDeviceSize)v->maxExt.width * v->maxExt.height * 3 / 2 * v->bps;
    VkBufferCreateInfo rci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, v->rdSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    VKCHK(v->vkCreateBuffer(v->dev, &rci, NULL, &v->rd));
    if (alloc_bind_buffer(v, v->rd, &v->rdMem, &v->rdCpu)) return -1;
    return 0;
}

static int submit_wait(XeVp9Vk *v, VkQueue q, VkCommandBuffer cb)
{
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
    VKCHK(v->vkResetFences(v->dev, 1, &v->fence));
    VKCHK(v->vkQueueSubmit(q, 1, &si, v->fence));
    VKCHK(v->vkWaitForFences(v->dev, 1, &v->fence, VK_TRUE, 2000000000ull));
    return 0;
}
static void barrier(XeVp9Vk *v, VkCommandBuffer cb, int i, VkImageLayout to, VkPipelineStageFlags2 dst, VkAccessFlags2 da)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, dst, da, v->layout[i], to,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, v->img[i], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    v->vkCmdPipelineBarrier2(cb, &di);
    v->layout[i] = to;
}

static void push_out(XeVp9Dec *d, int surf, int w, int h)
{
    if (d->nout < 8) { d->out[d->nout++] = (XeVp9Out){ surf, w, h }; d->busy[surf] = true; }
}
bool xevp9dec_pop(XeVp9Dec *d)
{
    if (!d->nout) return false;
    const XeVp9Out o = d->out[0];
    memmove(d->out, d->out + 1, sizeof d->out[0] * (size_t)--d->nout);
    d->cur_surf = o.surf; d->cur_w = o.w; d->cur_h = o.h;
    return true;
}
void xevp9dec_release(XeVp9Dec *d, int surf)
{
    if (surf < 0 || surf >= XEVP9_SURFACES) return;
    for (int i = 0; i < d->nout; i++) if (d->out[i].surf == surf) return;   // shown again (show_existing_frame) and still queued
    d->busy[surf] = false;
}

// ---- one frame (not a superframe) ----
static int decode_frame(XeVp9Dec *d, const uint8_t *data, size_t len)
{
    XeVp9Vk *v = d->vk;
    Vp9Hdr *h = &d->h;
    const int pr = vp9_parse(h, data, len);
    if (pr) { XERR("frame header parse failed (%d), %zu bytes", pr, len); return -1; }
    if (h->show_existing_frame) {
        const int s = d->ref_surf[h->frame_to_show_map_idx];
        if (s < 0) { XERR("show_existing_frame of an empty slot %d", h->frame_to_show_map_idx); return -1; }
        push_out(d, s, h->ref_width[h->frame_to_show_map_idx], h->ref_height[h->frame_to_show_map_idx]);
        return 1;   // a re-shown frame leaves the previous-frame state (UsePrevFrameMvs) as it was
    }
    if (h->bit_depth != d->bit_depth || h->subsampling_x != 1 || h->subsampling_y != 1) {
        XERR("%d-bit %s frame in a %d-bit 4:2:0 session", h->bit_depth, h->subsampling_x && h->subsampling_y ? "4:2:0" : "non-4:2:0", d->bit_depth);
        return -1;
    }
    if ((unsigned)h->width > v->maxExt.width || (unsigned)h->height > v->maxExt.height) {
        XERR("%dx%d is larger than the session (%ux%u)", h->width, h->height, v->maxExt.width, v->maxExt.height); return -1;
    }
    const bool intra = h->frame_type == 0 || h->intra_only;
    int surf = -1;
    for (int i = 0; i < XEVP9_SURFACES && surf < 0; i++) {
        bool used = d->busy[i];
        for (int k = 0; k < VP9_REFS; k++) if (d->ref_surf[k] == i) used = true;
        if (!used) surf = i;
    }
    if (surf < 0) { XERR("no free surface (the caller holds too many)"); return -1; }

    VkDeviceSize range = (len + v->bsSizeAlign - 1) / v->bsSizeAlign * v->bsSizeAlign;
    if (range > v->bsSize) { XERR("frame too large (%zu bytes)", len); return -1; }
    memcpy(v->bsCpu, data, len); memset(v->bsCpu + len, 0, (size_t)(range - len));

    VkVideoPictureResourceInfoKHR res[XEVP9_SURFACES];
    for (int i = 0; i < XEVP9_SURFACES; i++)
        res[i] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 },
            v->coded[i].width ? v->coded[i] : v->maxExt, 0, v->view[i] };
    res[surf].codedExtent = (VkExtent2D){ (uint32_t)h->width, (uint32_t)h->height };

    VkVideoReferenceSlotInfoKHR refs[3]; int nref = 0;
    VkVideoDecodeVP9PictureInfoKHR vp9pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_PICTURE_INFO_KHR };
    for (int i = 0; i < 3; i++) vp9pic.referenceNameSlotIndices[i] = -1;
    if (!intra) {
        for (int i = 0; i < 3; i++) {
            const int s = d->ref_surf[h->ref_frame_idx[i]];
            if (s < 0) { XERR("reference slot %d is empty", h->ref_frame_idx[i]); return -1; }
            vp9pic.referenceNameSlotIndices[i] = s;
            bool dup = false; for (int k = 0; k < nref; k++) if (refs[k].slotIndex == s) dup = true;
            if (!dup) refs[nref++] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, NULL, s, &res[s] };
        }
    }
    VkVideoReferenceSlotInfoKHR setup = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, NULL, surf, &res[surf] };
    VkVideoReferenceSlotInfoKHR bslots[4]; memcpy(bslots, refs, sizeof refs[0] * (size_t)nref);
    bslots[nref] = setup; bslots[nref].slotIndex = -1;

    StdVideoVP9ColorConfig cc = { 0 };
    cc.flags.color_range = (uint32_t)h->color_range; cc.BitDepth = (uint8_t)h->bit_depth;
    cc.subsampling_x = (uint8_t)h->subsampling_x; cc.subsampling_y = (uint8_t)h->subsampling_y;
    cc.color_space = (StdVideoVP9ColorSpace)h->color_space;
    StdVideoVP9LoopFilter lf = { 0 };
    lf.flags.loop_filter_delta_enabled = (uint32_t)h->lf_delta_enabled; lf.flags.loop_filter_delta_update = (uint32_t)h->lf_delta_update;
    lf.loop_filter_level = (uint8_t)h->lf_level; lf.loop_filter_sharpness = (uint8_t)h->lf_sharpness;
    lf.update_ref_delta = (uint8_t)h->lf_update_ref; lf.update_mode_delta = (uint8_t)h->lf_update_mode;
    for (int i = 0; i < 4; i++) lf.loop_filter_ref_deltas[i] = (int8_t)h->lf_ref_deltas[i];
    for (int i = 0; i < 2; i++) lf.loop_filter_mode_deltas[i] = (int8_t)h->lf_mode_deltas[i];
    StdVideoVP9Segmentation seg = { 0 };
    seg.flags.segmentation_update_map = (uint32_t)h->seg_update_map; seg.flags.segmentation_temporal_update = (uint32_t)h->seg_temporal_update;
    seg.flags.segmentation_update_data = (uint32_t)h->seg_update_data; seg.flags.segmentation_abs_or_delta_update = (uint32_t)h->seg_abs_or_delta_update;
    memcpy(seg.segmentation_tree_probs, h->seg_tree_probs, 7); memcpy(seg.segmentation_pred_prob, h->seg_pred_probs, 3);
    for (int i = 0; i < VP9_SEGMENTS; i++) {
        seg.FeatureEnabled[i] = h->seg_feature_enabled[i];
        for (int j = 0; j < VP9_SEG_FEATURES; j++) seg.FeatureData[i][j] = h->seg_feature_data[i][j];
    }
    StdVideoDecodeVP9PictureInfo pi = { 0 };
    pi.flags.error_resilient_mode = (uint32_t)h->error_resilient_mode; pi.flags.intra_only = (uint32_t)h->intra_only;
    pi.flags.allow_high_precision_mv = (uint32_t)h->allow_high_precision_mv;
    pi.flags.refresh_frame_context = (uint32_t)h->refresh_frame_context;
    pi.flags.frame_parallel_decoding_mode = (uint32_t)h->frame_parallel_decoding_mode;
    pi.flags.segmentation_enabled = (uint32_t)h->seg_enabled; pi.flags.show_frame = (uint32_t)h->show_frame;
    // libvpx's use_prev_frame_mvs: same size as the previous decoded frame, which was shown and not intra-only
    pi.flags.UsePrevFrameMvs = !h->error_resilient_mode && h->width == d->last_w && h->height == d->last_h &&
                               !d->last_intra && d->last_show;
    pi.profile = (StdVideoVP9Profile)h->profile; pi.frame_type = (StdVideoVP9FrameType)h->frame_type;
    pi.frame_context_idx = (uint8_t)h->frame_context_idx; pi.reset_frame_context = (uint8_t)h->reset_frame_context;
    pi.refresh_frame_flags = (uint8_t)h->refresh_frame_flags;
    for (int i = 1; i < 4; i++) if (h->ref_frame_sign_bias[i]) pi.ref_frame_sign_bias_mask |= (uint8_t)(1 << i);
    pi.interpolation_filter = (StdVideoVP9InterpolationFilter)h->interpolation_filter;
    pi.base_q_idx = (uint8_t)h->base_q_idx; pi.delta_q_y_dc = (int8_t)h->delta_q_y_dc;
    pi.delta_q_uv_dc = (int8_t)h->delta_q_uv_dc; pi.delta_q_uv_ac = (int8_t)h->delta_q_uv_ac;
    pi.tile_cols_log2 = (uint8_t)h->tile_cols_log2; pi.tile_rows_log2 = (uint8_t)h->tile_rows_log2;
    pi.pColorConfig = &cc; pi.pLoopFilter = &lf; pi.pSegmentation = &seg;
    vp9pic.pStdPictureInfo = &pi;
    vp9pic.uncompressedHeaderOffset = 0;
    vp9pic.compressedHeaderOffset = (uint32_t)h->uncompressed_size;
    vp9pic.tilesOffset = (uint32_t)(h->uncompressed_size + (size_t)h->header_size_in_bytes);
    VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &vp9pic, 0, v->bs, 0, range, res[surf],
        &setup, (uint32_t)nref, refs };

    VkCommandBuffer cb = v->cbDec;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    if (v->layout[surf] != VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR)
        barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR,
                VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR | VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR);
    VkVideoBeginCodingInfoKHR bci = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, v->session, VK_NULL_HANDLE, (uint32_t)nref + 1, bslots };
    v->vkCmdBeginVideoCodingKHR(cb, &bci);
    if (!v->reset_done) {
        VkVideoCodingControlInfoKHR ccl = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
        v->vkCmdControlVideoCodingKHR(cb, &ccl);
        v->reset_done = true;
    }
    v->vkCmdDecodeVideoKHR(cb, &di);
    VkVideoEndCodingInfoKHR eci = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    v->vkCmdEndVideoCodingKHR(cb, &eci);
    VKCHK(v->vkEndCommandBuffer(cb));
    const double t0 = now_ms();
    if (submit_wait(v, v->qDec, cb)) return -1;
    d->engine_ms = now_ms() - t0;
    v->coded[surf] = res[surf].codedExtent;
    if (d->verbose)
        printf("  dec: surf %2d %s %dx%d q %d refresh %02x refs %d/%d/%d show %d, %.2f ms\n", surf,
               h->frame_type == 0 ? "KEY" : h->intra_only ? "INTRA" : "INTER", h->width, h->height, h->base_q_idx,
               h->refresh_frame_flags, h->ref_frame_idx[0], h->ref_frame_idx[1], h->ref_frame_idx[2], h->show_frame, d->engine_ms);
    for (int i = 0; i < VP9_REFS; i++) if (h->refresh_frame_flags & (1 << i)) d->ref_surf[i] = surf;
    vp9_refresh(h);
    d->last_w = h->width; d->last_h = h->height; d->last_show = h->show_frame; d->last_intra = h->intra_only;
    if (h->show_frame) { push_out(d, surf, h->width, h->height); return 1; }
    return 0;
}

int xevp9dec_sample(XeVp9Dec *d, const uint8_t *data, size_t len)
{
    size_t sizes[8];
    const int n = vp9_superframe(data, len, sizes);
    if (!n) { XERR("bad superframe index (%zu bytes)", len); return -1; }
    int shown = 0;
    for (int i = 0; i < n; i++) {
        if (sizes[i] == 0) continue;
        const int r = decode_frame(d, data, sizes[i]);
        if (r < 0) return r;
        shown += r; data += sizes[i];
    }
    return shown;
}

int xevp9dec_read(XeVp9Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h)
{
    XeVp9Vk *v = d->vk;
    if (surf < 0 || surf >= XEVP9_SURFACES) return -1;
    const unsigned aw = (v->coded[surf].width + 1) & ~1u, ah = (v->coded[surf].height + 1) & ~1u, b = v->bps;
    if (w > aw || h > ah) return -1;
    VkCommandBuffer cb = v->cbXfer;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy c[2] = {
        { 0, aw, ah, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { aw, ah, 1 } },
        { (VkDeviceSize)aw * ah * b, aw / 2, ah / 2, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { aw / 2, ah / 2, 1 } } };
    const VkBuffer to = xehost_target(&v->host, y, ystride, uv, uvstride, 0, 0, w, h, b, c);
    v->vkCmdCopyImageToBuffer(cb, v->img[surf], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to ? to : v->rd, 2, c);
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    VKCHK(v->vkEndCommandBuffer(cb));
    if (submit_wait(v, v->qXfer, cb)) return -1;
    if (to) return 0;
    for (unsigned r = 0; r < h; r++) memcpy(y + r * ystride, v->rdCpu + (size_t)r * aw * b, (size_t)w * b);
    const uint8_t *cp = v->rdCpu + (size_t)aw * ah * b;
    const size_t cw = (size_t)((w + 1) & ~1u) * b;
    for (unsigned r = 0; r < (h + 1) / 2; r++) memcpy(uv + r * uvstride, cp + (size_t)r * aw * b, cw);
    return 0;
}

int xevp9dec_open(XeVp9Dec *d, int profile, unsigned maxW, unsigned maxH)
{
    memset(d, 0, sizeof *d);
    if (profile != 0 && profile != 2) { XERR("profile %d is not supported (0 and 2 are)", profile); return -1; }
    d->profile = profile; d->bit_depth = profile == 2 ? 10 : 8;
    for (int i = 0; i < VP9_REFS; i++) d->ref_surf[i] = -1;
    vp9_init(&d->h);
    d->vk = calloc(1, sizeof *d->vk);
    if (!d->vk || vk_open(d->vk, profile, maxW, maxH)) { xevp9dec_close(d); return -1; }
    return 0;
}

void xevp9dec_close(XeVp9Dec *d)
{
    XeVp9Vk *v = d->vk;
    if (v) {
        if (v->dev) { v->vkDeviceWaitIdle(v->dev); xehost_close(&v->host); v->vkDestroyDevice(v->dev, NULL); }
        if (v->inst && v->vkDestroyInstance) v->vkDestroyInstance(v->inst, NULL);
        free(v);
    }
    memset(d, 0, sizeof *d);
}
