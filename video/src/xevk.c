// xevk.c: see xevk.h. The setup is xevp9dec.c's, made codec-neutral.
#include "xevk.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void (*xevk_log)(const char *msg);
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xevk_log) xevk_log(e_); else fprintf(stderr, "xevk: %s\n", e_); } while (0)
#define VKCHK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { XERR("%s = %d (line %d)", #x, r_, __LINE__); return -1; } } while (0)
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static int mem_type(XeVkVid *v, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp; v->vkGetPhysicalDeviceMemoryProperties(v->pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}
static int alloc_bind_buffer(XeVkVid *v, VkBuffer b, VkDeviceMemory *m, uint8_t **cpu)
{
    VkMemoryRequirements r; v->vkGetBufferMemoryRequirements(v->dev, b, &r);
    int t = mem_type(v, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (t < 0) { XERR("no host-visible memory"); return -1; }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, (uint32_t)t };
    VKCHK(v->vkAllocateMemory(v->dev, &ai, NULL, m)); if (v->nmem < 96) v->mem[v->nmem++] = *m;
    VKCHK(v->vkBindBufferMemory(v->dev, b, *m, 0));
    VKCHK(v->vkMapMemory(v->dev, *m, 0, VK_WHOLE_SIZE, 0, (void **)cpu));
    return 0;
}

static int open_instance(XeVkVid *v, const char *name)
{
    const char *dbg = getenv("ANV_DEBUG");   // older ANV builds keep the video queue behind a debug flag
    if (!dbg || !strstr(dbg, "video-decode")) {
        char b[256]; snprintf(b, sizeof b, "%s%svideo-decode", dbg ? dbg : "", dbg && *dbg ? "," : "");
        setenv("ANV_DEBUG", b, 1);
    }
    if (!getenv("VK_ICD_FILENAMES") && !getenv("VK_DRIVER_FILES")) setenv("VK_ICD_FILENAMES", "/Library/GPUBundles/nvmtl-xe/intel_icd.json", 1);
    const char *lp = getenv("XEVIDEO_VULKAN") ? getenv("XEVIDEO_VULKAN") : "/Library/GPUBundles/nvmtl-xe/libvulkan.dylib";
    if (!(v->lib = dlopen(lp, RTLD_NOW | RTLD_LOCAL))) { XERR("%s", dlerror()); return -1; }
    v->gipa = (PFN_vkGetInstanceProcAddr)dlsym(v->lib, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance ci = v->gipa ? (PFN_vkCreateInstance)v->gipa(NULL, "vkCreateInstance") : NULL;
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, name, 1, NULL, 0, VK_API_VERSION_1_3 };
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
    XEVK_FUNCS(X)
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
    return 0;
}

int xevk_open(XeVkVid *v, const XeVkCfg *c)
{
    memset(v, 0, sizeof *v);
    if (c->nsurf > XEVK_MAX_SURFACES) { XERR("%d surfaces asked, %d at most", c->nsurf, XEVK_MAX_SURFACES); return -1; }
    v->nsurf = c->nsurf;
    if (open_instance(v, c->name)) return -1;
    const bool ten = c->bitDepth == 10;
    v->bps = ten ? 2 : 1;
    const VkVideoComponentBitDepthFlagBitsKHR depth = ten ? VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
    v->prof = (VkVideoProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, c->codecProfile, c->op,
        VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, depth, depth };
    v->profList = (VkVideoProfileListInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &v->prof };
    VkVideoDecodeCapabilitiesKHR deccaps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, c->codecCaps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &deccaps };
    VKCHK(v->vkGetPhysicalDeviceVideoCapabilitiesKHR(v->pd, &v->prof, &caps));
    if (!(deccaps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR)) {
        XERR("the device needs separate output pictures (not written)"); return -1;
    }
    if (caps.maxDpbSlots < (uint32_t)c->nsurf) { XERR("the device has %u DPB slots, %d needed", caps.maxDpbSlots, c->nsurf); return -1; }
    v->stdHeader = caps.stdHeaderVersion;
    v->bsAlign = caps.minBitstreamBufferOffsetAlignment; v->bsSizeAlign = caps.minBitstreamBufferSizeAlignment ? caps.minBitstreamBufferSizeAlignment : 1;
    const unsigned gw = caps.pictureAccessGranularity.width ? caps.pictureAccessGranularity.width : 8;
    const unsigned gh = caps.pictureAccessGranularity.height ? caps.pictureAccessGranularity.height : 8;
    v->maxExt = (VkExtent2D){ (c->maxW + gw - 1) / gw * gw, (c->maxH + gh - 1) / gh * gh };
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
    const char *ext[] = { "VK_KHR_video_queue", "VK_KHR_video_decode_queue", c->ext, "VK_EXT_external_memory_host" };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, c->features };
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f13 };
    f11.samplerYcbcrConversion = VK_TRUE;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f11, 0, v->qfXfer == v->qfDec ? 1u : 2u, qci, 0, NULL, direct ? 4u : 3u, ext, NULL };
    VKCHK(v->vkCreateDevice(v->pd, &dci, NULL, &v->dev));
    if (direct) xehost_open(&v->host, v->gipa, v->inst, v->pd, v->dev);
#define X(f) if (!(v->f = (PFN_##f)v->vkGetDeviceProcAddr(v->dev, #f))) { XERR("no %s", #f); return -1; }
    XEVK_DFUNCS(X)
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
        v->fmt, v->maxExt, v->fmt, (uint32_t)c->nsurf, (uint32_t)c->maxRefs, &v->stdHeader };
    VKCHK(v->vkCreateVideoSessionKHR(v->dev, &sci, NULL, &v->session));
    uint32_t mn = 0; v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, NULL);
    VkVideoSessionMemoryRequirementsKHR mr[64]; if (mn > 64) { XERR("%u session memory bindings", mn); return -1; }
    for (uint32_t i = 0; i < mn; i++) mr[i] = (VkVideoSessionMemoryRequirementsKHR){ VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR };
    v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, mr);
    VkBindVideoSessionMemoryInfoKHR bi[64];
    for (uint32_t i = 0; i < mn; i++) {
        int t = mem_type(v, mr[i].memoryRequirements.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr[i].memoryRequirements.size, (uint32_t)t };
        VkDeviceMemory m; VKCHK(v->vkAllocateMemory(v->dev, &mai, NULL, &m)); if (v->nmem < 96) v->mem[v->nmem++] = m;
        bi[i] = (VkBindVideoSessionMemoryInfoKHR){ VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR, NULL, mr[i].memoryBindIndex, m, 0, mr[i].memoryRequirements.size };
    }
    if (mn) VKCHK(v->vkBindVideoSessionMemoryKHR(v->dev, v->session, mn, bi));

    const uint32_t fams[2] = { v->qfDec, v->qfXfer };
    for (int i = 0; i < c->nsurf; i++) {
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
        VkDeviceMemory m; VKCHK(v->vkAllocateMemory(v->dev, &mai, NULL, &m)); if (v->nmem < 96) v->mem[v->nmem++] = m;
        VKCHK(v->vkBindImageMemory(v->dev, v->img[i], m, 0));
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, v->img[i], VK_IMAGE_VIEW_TYPE_2D, v->fmt,
            { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VKCHK(v->vkCreateImageView(v->dev, &vci, NULL, &v->view[i]));
        v->layout[i] = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    // bitstream: a compressed picture is at most about 2 bytes per pixel
    v->bsSize = (VkDeviceSize)v->maxExt.width * v->maxExt.height * 2 > (8u << 20) ? (VkDeviceSize)v->maxExt.width * v->maxExt.height * 2 : (8u << 20);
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

void xevk_close(XeVkVid *v)
{
    if (v->dev) {
        v->vkDeviceWaitIdle(v->dev);
        if (v->params) v->vkDestroyVideoSessionParametersKHR(v->dev, v->params, NULL);
        if (v->session) v->vkDestroyVideoSessionKHR(v->dev, v->session, NULL);
        for (int i = 0; i < v->nmem; i++) v->vkFreeMemory(v->dev, v->mem[i], NULL);
        xehost_close(&v->host); v->vkDestroyDevice(v->dev, NULL);
    }
    if (v->inst && v->vkDestroyInstance) v->vkDestroyInstance(v->inst, NULL);
    memset(v, 0, sizeof *v);
}

int xevk_bitstream(XeVkVid *v, const uint8_t *data, size_t len)
{
    const VkDeviceSize range = (len + v->bsSizeAlign - 1) / v->bsSizeAlign * v->bsSizeAlign;
    if (range > v->bsSize) { XERR("picture too large (%zu bytes)", len); return -1; }
    memcpy(v->bsCpu, data, len); memset(v->bsCpu + len, 0, (size_t)(range - len));
    v->bsRange = range;
    return 0;
}

VkVideoPictureResourceInfoKHR xevk_res(XeVkVid *v, int surf, VkExtent2D coded)
{
    return (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, coded, 0, v->view[surf] };
}

static int submit_wait(XeVkVid *v, VkQueue q, VkCommandBuffer cb)
{
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
    VKCHK(v->vkResetFences(v->dev, 1, &v->fence));
    VKCHK(v->vkQueueSubmit(q, 1, &si, v->fence));
    VKCHK(v->vkWaitForFences(v->dev, 1, &v->fence, VK_TRUE, 2000000000ull));
    return 0;
}
static void barrier(XeVkVid *v, VkCommandBuffer cb, int i, VkImageLayout to, VkPipelineStageFlags2 dst, VkAccessFlags2 da)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, dst, da, v->layout[i], to,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, v->img[i], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    v->vkCmdPipelineBarrier2(cb, &di);
    v->layout[i] = to;
}

int xevk_decode(XeVkVid *v, VkVideoDecodeInfoKHR *di, double *ms)
{
    const int surf = di->pSetupReferenceSlot->slotIndex;
    if (surf < 0 || surf >= v->nsurf || di->referenceSlotCount > XEVK_MAX_SURFACES) { XERR("bad decode slots"); return -1; }
    di->srcBuffer = v->bs; di->srcBufferOffset = 0; di->srcBufferRange = v->bsRange;
    // begin coding lists the references and the current picture's slot (-1: being activated by this decode)
    VkVideoReferenceSlotInfoKHR bslots[XEVK_MAX_SURFACES + 1];
    memcpy(bslots, di->pReferenceSlots, sizeof bslots[0] * di->referenceSlotCount);
    bslots[di->referenceSlotCount] = *di->pSetupReferenceSlot; bslots[di->referenceSlotCount].slotIndex = -1;

    VkCommandBuffer cb = v->cbDec;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    if (v->layout[surf] != VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR)
        barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR,
                VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR | VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR);
    VkVideoBeginCodingInfoKHR bci = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, v->session, v->params,
        di->referenceSlotCount + 1, bslots };
    v->vkCmdBeginVideoCodingKHR(cb, &bci);
    if (!v->reset_done) {
        VkVideoCodingControlInfoKHR cc = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
        v->vkCmdControlVideoCodingKHR(cb, &cc);
        v->reset_done = true;
    }
    v->vkCmdDecodeVideoKHR(cb, di);
    VkVideoEndCodingInfoKHR eci = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    v->vkCmdEndVideoCodingKHR(cb, &eci);
    VKCHK(v->vkEndCommandBuffer(cb));
    const double t0 = now_ms();
    if (submit_wait(v, v->qDec, cb)) return -1;
    if (ms) *ms = now_ms() - t0;
    v->coded[surf] = di->dstPictureResource.codedExtent;
    return 0;
}

int xevk_read(XeVkVid *v, int surf, unsigned x0, unsigned y0, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride,
              unsigned w, unsigned h)
{
    if (surf < 0 || surf >= v->nsurf) return -1;
    unsigned aw = (v->coded[surf].width + 1) & ~1u, ah = (v->coded[surf].height + 1) & ~1u;
    if (aw > v->maxExt.width) aw = v->maxExt.width;
    if (ah > v->maxExt.height) ah = v->maxExt.height;
    const unsigned b = v->bps;
    x0 &= ~1u; y0 &= ~1u;
    if (x0 + w > aw || y0 + h > ah) return -1;
    VkCommandBuffer cb = v->cbXfer;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy c[2] = {
        { 0, aw, ah, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { aw, ah, 1 } },
        { (VkDeviceSize)aw * ah * b, aw / 2, ah / 2, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { aw / 2, ah / 2, 1 } } };
    const VkBuffer to = xehost_target(&v->host, y, ystride, uv, uvstride, x0, y0, w, h, b, c);
    v->vkCmdCopyImageToBuffer(cb, v->img[surf], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to ? to : v->rd, 2, c);
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    VKCHK(v->vkEndCommandBuffer(cb));
    if (submit_wait(v, v->qXfer, cb)) return -1;
    if (to) return 0;
    const uint8_t *yp = v->rdCpu + ((size_t)y0 * aw + x0) * b;
    for (unsigned r = 0; r < h; r++) memcpy(y + r * ystride, yp + (size_t)r * aw * b, (size_t)w * b);
    const uint8_t *cp = v->rdCpu + (size_t)aw * ah * b + ((size_t)(y0 / 2) * aw + x0) * b;
    const size_t cw = (size_t)((w + 1) & ~1u) * b;
    for (unsigned r = 0; r < (h + 1) / 2; r++) memcpy(uv + r * uvstride, cp + (size_t)r * aw * b, cw);
    return 0;
}
