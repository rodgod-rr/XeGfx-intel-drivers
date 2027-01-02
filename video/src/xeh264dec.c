// xeh264dec.c: H.264 on the Intel video engine through Vulkan Video (see xeh264dec.h).
// Picture management from NullMoth's vendor/nvenc/src/dec.c (mickys/nvenc, MIT, video/third_party/LICENSE.nvenc).
#include "xeh264dec.h"
#include "../../plugin/xg_env.h"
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
    X(vkGetVideoSessionMemoryRequirementsKHR) X(vkBindVideoSessionMemoryKHR) X(vkCreateVideoSessionParametersKHR) \
    X(vkDestroyVideoSessionParametersKHR) X(vkCmdBeginVideoCodingKHR) X(vkCmdEndVideoCodingKHR) \
    X(vkCmdControlVideoCodingKHR) X(vkCmdDecodeVideoKHR) X(vkCmdPipelineBarrier2) X(vkCmdCopyImageToBuffer) \
    X(vkDeviceWaitIdle) X(vkDestroyDevice)

struct XeVk {
    void *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define X(f) PFN_##f f;
    XE_VK_FUNCS(X) XE_VK_DFUNCS(X)
#undef X
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev;
    uint32_t qfDec, qfXfer; VkQueue qDec, qXfer;
    VkCommandPool poolDec, poolXfer; VkCommandBuffer cbDec, cbXfer; VkFence fence;
    VkVideoDecodeH264ProfileInfoKHR h264prof; VkVideoProfileInfoKHR prof; VkVideoProfileListInfoKHR profList;
    VkVideoSessionKHR session; VkVideoSessionParametersKHR params; bool reset_done;
    VkFormat fmt; VkExtent2D maxExt;
    VkDeviceSize bsAlign, bsSizeAlign;
    VkBuffer bs; VkDeviceMemory bsMem; uint8_t *bsCpu; VkDeviceSize bsSize;
    VkImage img[XEDEC_SURFACES]; VkImageView view[XEDEC_SURFACES]; VkImageLayout layout[XEDEC_SURFACES];
    VkBuffer rd; VkDeviceMemory rdMem; uint8_t *rdCpu; VkDeviceSize rdSize;
    XeHost host;   // copies straight into the client's surface
    VkExtent2D coded[XEDEC_SURFACES];
};

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
void (*xeh264dec_log)(const char *msg);   // where the decoder's errors go (NULL: stderr)
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xeh264dec_log) xeh264dec_log(e_); else fprintf(stderr, "xeh264dec: %s\n", e_); } while (0)
#define VKCHK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { XERR("%s = %d (line %d)", #x, r_, __LINE__); return -1; } } while (0)

static int mem_type(XeVk *v, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp; v->vkGetPhysicalDeviceMemoryProperties(v->pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}
static int alloc_bind_buffer(XeVk *v, VkBuffer b, VkDeviceMemory *m, uint8_t **cpu)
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

// ---- Vulkan setup: the Intel device, a decode queue, a transfer queue, the H.264 session and its pictures ----
static int vk_open(XeVk *v, unsigned maxW, unsigned maxH)
{
    // ANV keeps its video queue behind a debug flag (anv_physical_device.c, ANV_DEBUG_VIDEO_DECODE)
    const char *dbg = getenv("ANV_DEBUG");
    if (!dbg || !strstr(dbg, "video-decode")) {
        char b[256]; snprintf(b, sizeof b, "%s%svideo-decode", dbg ? dbg : "", dbg && *dbg ? "," : "");
        xg_setenv("ANV_DEBUG", b, 1);
    }
    // the XeGfx ANV (the Metal plugin sets the same in the processes it starts Vulkan in; VTDecoderXPCService has none)
    if (!getenv("VK_ICD_FILENAMES") && !getenv("VK_DRIVER_FILES")) xg_setenv("VK_ICD_FILENAMES", "/Library/GPUBundles/nvmtl-xe/intel_icd.json", 1);
    const char *lp = getenv("XEVIDEO_VULKAN") ? getenv("XEVIDEO_VULKAN") : "/Library/GPUBundles/nvmtl-xe/libvulkan.dylib";
    if (!(v->lib = dlopen(lp, RTLD_NOW | RTLD_LOCAL))) { XERR("%s", dlerror()); return -1; }
    v->gipa = (PFN_vkGetInstanceProcAddr)dlsym(v->lib, "vkGetInstanceProcAddr");
    PFN_vkCreateInstance ci = (PFN_vkCreateInstance)v->gipa(NULL, "vkCreateInstance");
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "xeh264dec", 1, NULL, 0, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 0, NULL };
    VkResult cr = ci ? ci(&ic, NULL, &v->inst) : VK_ERROR_INITIALIZATION_FAILED;
    if (cr != VK_SUCCESS && !getenv("XEVIDEO_VULKAN")) {
        // the loader found no driver: in Safari's WebKit.GPU it ignores VK_ICD_FILENAMES (-9, VK_ERROR_INCOMPATIBLE_DRIVER).
        // Open the driver itself, as the Metal plugin does in the same process (same image, so its fixes stay in place).
        void *icd = dlopen("/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib", RTLD_NOW | RTLD_LOCAL);
        PFN_vkGetInstanceProcAddr g = icd ? (PFN_vkGetInstanceProcAddr)dlsym(icd, "vk_icdGetInstanceProcAddr") : NULL;
        if (g && (ci = (PFN_vkCreateInstance)g(NULL, "vkCreateInstance")) && ci(&ic, NULL, &v->inst) == VK_SUCCESS) {
            XERR("loader vkCreateInstance = %d: the driver is opened directly", (int)cr);
            v->gipa = g;
            cr = VK_SUCCESS;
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

    // profile: H.264 High, progressive, 4:2:0 8-bit (High decoders take Main and Constrained Baseline streams)
    v->h264prof = (VkVideoDecodeH264ProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PROFILE_INFO_KHR, NULL,
        STD_VIDEO_H264_PROFILE_IDC_HIGH, VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_PROGRESSIVE_KHR };
    v->prof = (VkVideoProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, &v->h264prof,
        VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR, VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
        VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR };
    v->profList = (VkVideoProfileListInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &v->prof };
    VkVideoDecodeH264CapabilitiesKHR h264caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR deccaps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &h264caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &deccaps };
    VKCHK(v->vkGetPhysicalDeviceVideoCapabilitiesKHR(v->pd, &v->prof, &caps));
    if (!(deccaps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR)) {
        XERR("the device needs separate output pictures (not written yet)"); return -1;
    }
    v->bsAlign = caps.minBitstreamBufferOffsetAlignment; v->bsSizeAlign = caps.minBitstreamBufferSizeAlignment;
    const unsigned gw = caps.pictureAccessGranularity.width ? caps.pictureAccessGranularity.width : 16;
    const unsigned gh = caps.pictureAccessGranularity.height ? caps.pictureAccessGranularity.height : 16;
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
    v->fmt = VK_FORMAT_UNDEFINED;
    for (uint32_t i = 0; i < fn; i++) if (fp[i].format == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM) v->fmt = fp[i].format;
    if (v->fmt == VK_FORMAT_UNDEFINED) { XERR("no NV12 decode picture format"); return -1; }

    // device with the decode queue and, if it is another family, a transfer queue for reading pictures back
    const float pr = 1.0f;
    VkDeviceQueueCreateInfo qci[2] = {
        { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfDec, 1, &pr },
        { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfXfer, 1, &pr } };
    const bool direct = xehost_wanted(v->gipa, v->inst, v->pd);
    const char *ext[] = { "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_h264", "VK_EXT_external_memory_host" };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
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

    // video session with its memory
    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, v->qfDec, 0, &v->prof,
        v->fmt, v->maxExt, v->fmt, XEDEC_SURFACES, 16, &caps.stdHeaderVersion };
    VKCHK(v->vkCreateVideoSessionKHR(v->dev, &sci, NULL, &v->session));
    uint32_t mn = 0; v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, NULL);
    VkVideoSessionMemoryRequirementsKHR mr[16]; if (mn > 16) mn = 16;
    for (uint32_t i = 0; i < mn; i++) mr[i] = (VkVideoSessionMemoryRequirementsKHR){ VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR };
    v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, mr);
    VkBindVideoSessionMemoryInfoKHR bi[16];
    for (uint32_t i = 0; i < mn; i++) {
        int t = mem_type(v, mr[i].memoryRequirements.memoryTypeBits, 0);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr[i].memoryRequirements.size, (uint32_t)t };
        VkDeviceMemory m; VKCHK(v->vkAllocateMemory(v->dev, &mai, NULL, &m));
        bi[i] = (VkBindVideoSessionMemoryInfoKHR){ VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR, NULL, mr[i].memoryBindIndex, m, 0, mr[i].memoryRequirements.size };
    }
    if (mn) VKCHK(v->vkBindVideoSessionMemoryKHR(v->dev, v->session, mn, bi));

    // pictures: one image each, DPB and output at once, shared with the transfer queue for reading back
    const uint32_t fams[2] = { v->qfDec, v->qfXfer };
    for (int i = 0; i < XEDEC_SURFACES; i++) {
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
    // bitstream buffer (one access unit) and the read-back buffer (one NV12 picture)
    v->bsSize = 4u << 20;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &v->profList, 0, v->bsSize,
        VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    VKCHK(v->vkCreateBuffer(v->dev, &bci, NULL, &v->bs));
    if (alloc_bind_buffer(v, v->bs, &v->bsMem, &v->bsCpu)) return -1;
    v->rdSize = (VkDeviceSize)v->maxExt.width * v->maxExt.height * 3 / 2;
    VkBufferCreateInfo rci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, v->rdSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    VKCHK(v->vkCreateBuffer(v->dev, &rci, NULL, &v->rd));
    if (alloc_bind_buffer(v, v->rd, &v->rdMem, &v->rdCpu)) return -1;
    return 0;
}

static int submit_wait(XeVk *v, VkQueue q, VkCommandBuffer cb)
{
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
    VKCHK(v->vkResetFences(v->dev, 1, &v->fence));
    VKCHK(v->vkQueueSubmit(q, 1, &si, v->fence));
    VKCHK(v->vkWaitForFences(v->dev, 1, &v->fence, VK_TRUE, 2000000000ull));
    return 0;
}

static void barrier(XeVk *v, VkCommandBuffer cb, int i, VkImageLayout to, VkPipelineStageFlags2 dst, VkAccessFlags2 da)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL,
        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, dst, da, v->layout[i], to,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, v->img[i], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    v->vkCmdPipelineBarrier2(cb, &di);
    v->layout[i] = to;
}

// ---- parameter sets: H264Sps / H264Pps to the Vulkan Std structures, one parameters object for all of them ----
static StdVideoH264LevelIdc level(int idc)
{
    static const int t[] = { 10, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52, 60, 61, 62 };
    for (int i = 0; i < 19; i++) if (t[i] == idc) return (StdVideoH264LevelIdc)i;
    return idc < 10 ? STD_VIDEO_H264_LEVEL_IDC_1_0 : STD_VIDEO_H264_LEVEL_IDC_6_2;
}
static int update_params(XeH264Dec *d)
{
    XeVk *v = d->vk;
    // per thread: an app can open several decoders at once, each on its own thread (issue 66)
    static __thread StdVideoH264SequenceParameterSet sps[32]; static __thread StdVideoH264PictureParameterSet pps[256];
    static __thread StdVideoH264ScalingLists ssl[32], psl[256]; static __thread int32_t off[32][256];
    uint32_t ns = 0, np = 0;
    for (int i = 0; i < 32; i++) {
        const H264Sps *s = &d->params.sps[i]; if (!s->valid) continue;
        StdVideoH264SequenceParameterSet *o = &sps[ns]; memset(o, 0, sizeof *o);
        o->flags.constraint_set0_flag = (s->constraint_flags >> 7) & 1; o->flags.constraint_set1_flag = (s->constraint_flags >> 6) & 1;
        o->flags.constraint_set2_flag = (s->constraint_flags >> 5) & 1; o->flags.constraint_set3_flag = (s->constraint_flags >> 4) & 1;
        o->flags.constraint_set4_flag = (s->constraint_flags >> 3) & 1; o->flags.constraint_set5_flag = (s->constraint_flags >> 2) & 1;
        o->flags.direct_8x8_inference_flag = s->direct_8x8_inference_flag;
        o->flags.mb_adaptive_frame_field_flag = s->mb_adaptive_frame_field_flag;
        o->flags.frame_mbs_only_flag = s->frame_mbs_only_flag;
        o->flags.delta_pic_order_always_zero_flag = s->delta_pic_order_always_zero_flag;
        o->flags.separate_colour_plane_flag = s->separate_colour_plane_flag;
        o->flags.gaps_in_frame_num_value_allowed_flag = s->gaps_in_frame_num_value_allowed_flag;
        o->flags.qpprime_y_zero_transform_bypass_flag = s->qpprime_y_zero_transform_bypass_flag;
        o->flags.frame_cropping_flag = s->frame_cropping_flag;
        o->flags.seq_scaling_matrix_present_flag = s->seq_scaling_matrix_present_flag;
        o->profile_idc = (StdVideoH264ProfileIdc)s->profile_idc; o->level_idc = level(s->level_idc);
        o->chroma_format_idc = (StdVideoH264ChromaFormatIdc)s->chroma_format_idc;
        o->seq_parameter_set_id = (uint8_t)s->sps_id;
        o->bit_depth_luma_minus8 = (uint8_t)s->bit_depth_luma_minus8; o->bit_depth_chroma_minus8 = (uint8_t)s->bit_depth_chroma_minus8;
        o->log2_max_frame_num_minus4 = (uint8_t)s->log2_max_frame_num_minus4;
        o->pic_order_cnt_type = (StdVideoH264PocType)s->pic_order_cnt_type;
        o->offset_for_non_ref_pic = s->offset_for_non_ref_pic; o->offset_for_top_to_bottom_field = s->offset_for_top_to_bottom_field;
        o->log2_max_pic_order_cnt_lsb_minus4 = (uint8_t)s->log2_max_pic_order_cnt_lsb_minus4;
        o->num_ref_frames_in_pic_order_cnt_cycle = (uint8_t)s->num_ref_frames_in_pic_order_cnt_cycle;
        o->max_num_ref_frames = (uint8_t)s->max_num_ref_frames;
        o->pic_width_in_mbs_minus1 = (uint32_t)s->pic_width_in_mbs_minus1;
        o->pic_height_in_map_units_minus1 = (uint32_t)s->pic_height_in_map_units_minus1;
        o->frame_crop_left_offset = (uint32_t)s->crop_left; o->frame_crop_right_offset = (uint32_t)s->crop_right;
        o->frame_crop_top_offset = (uint32_t)s->crop_top; o->frame_crop_bottom_offset = (uint32_t)s->crop_bottom;
        for (int k = 0; k < s->num_ref_frames_in_pic_order_cnt_cycle && k < 255; k++) off[ns][k] = s->offset_for_ref_frame[k];
        o->pOffsetForRefFrame = off[ns];
        if (s->seq_scaling_matrix_present_flag) {
            StdVideoH264ScalingLists *l = &ssl[ns]; memset(l, 0, sizeof *l);
            l->scaling_list_present_mask = 0xfff;
            memcpy(l->ScalingList4x4, s->scaling4x4, sizeof l->ScalingList4x4); memcpy(l->ScalingList8x8, s->scaling8x8, sizeof l->ScalingList8x8);
            o->pScalingLists = l;
        }
        ns++;
    }
    for (int i = 0; i < 256; i++) {
        const H264Pps *p = &d->params.pps[i]; if (!p->valid) continue;
        StdVideoH264PictureParameterSet *o = &pps[np]; memset(o, 0, sizeof *o);
        o->flags.transform_8x8_mode_flag = p->transform_8x8_mode_flag;
        o->flags.redundant_pic_cnt_present_flag = p->redundant_pic_cnt_present_flag;
        o->flags.constrained_intra_pred_flag = p->constrained_intra_pred_flag;
        o->flags.deblocking_filter_control_present_flag = p->deblocking_filter_control_present_flag;
        o->flags.weighted_pred_flag = p->weighted_pred_flag;
        o->flags.bottom_field_pic_order_in_frame_present_flag = p->bottom_field_pic_order_in_frame_present_flag;
        o->flags.entropy_coding_mode_flag = p->entropy_coding_mode_flag;
        // the parser keeps the effective lists of each PPS (after the fall-back rules): hand them over as the PPS's own
        o->flags.pic_scaling_matrix_present_flag = 1;
        StdVideoH264ScalingLists *l = &psl[np]; memset(l, 0, sizeof *l);
        l->scaling_list_present_mask = 0xfff;
        memcpy(l->ScalingList4x4, p->scaling4x4, sizeof l->ScalingList4x4); memcpy(l->ScalingList8x8, p->scaling8x8, sizeof l->ScalingList8x8);
        o->pScalingLists = l;
        o->seq_parameter_set_id = (uint8_t)p->sps_id; o->pic_parameter_set_id = (uint8_t)p->pps_id;
        o->num_ref_idx_l0_default_active_minus1 = (uint8_t)p->num_ref_idx_l0_default_active_minus1;
        o->num_ref_idx_l1_default_active_minus1 = (uint8_t)p->num_ref_idx_l1_default_active_minus1;
        o->weighted_bipred_idc = (StdVideoH264WeightedBipredIdc)p->weighted_bipred_idc;
        o->pic_init_qp_minus26 = (int8_t)p->pic_init_qp_minus26; o->pic_init_qs_minus26 = (int8_t)p->pic_init_qs_minus26;
        o->chroma_qp_index_offset = (int8_t)p->chroma_qp_index_offset;
        o->second_chroma_qp_index_offset = (int8_t)p->second_chroma_qp_index_offset;
        np++;
    }
    VkVideoDecodeH264SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, ns, sps, np, pps };
    VkVideoDecodeH264SessionParametersCreateInfoKHR h = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 32, 256, &add };
    VkVideoSessionParametersCreateInfoKHR ci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &h, 0, VK_NULL_HANDLE, v->session };
    if (v->params) v->vkDestroyVideoSessionParametersKHR(v->dev, v->params, NULL);
    v->params = VK_NULL_HANDLE;
    VKCHK(v->vkCreateVideoSessionParametersKHR(v->dev, &ci, NULL, &v->params));
    d->params_dirty = false;
    return 0;
}

// ---- reference marking, from dec.c ----
static int max_frame_num(const H264Sps *s) { return 1 << (s->log2_max_frame_num_minus4 + 4); }
static int fnwrap(const XeDecRef *r, int cur_fn, int maxfn) { return r->frame_num > cur_fn ? r->frame_num - maxfn : r->frame_num; }
static void upd(XeDecRef *r) { r->ref = (r->mark[0] == 2 || r->mark[1] == 2) ? 2 : (r->mark[0] || r->mark[1]) ? 1 : 0; }
static void unmark_long(XeDecRef *r) { for (int p = 0; p < 2; p++) if (r->mark[p] == 2) r->mark[p] = 0; upd(r); }
static void trim(XeH264Dec *d) { while (d->ndpb > 0 && !d->dpb[d->ndpb - 1].ref) d->ndpb--; }

static void mark(XeH264Dec *d, const H264Sps *s, const H264Slice *sl, int surf, int top, int bot)
{
    if (!sl->nal_ref_idc) return;
    const bool field = sl->field_pic_flag; const int par = sl->bottom_field_flag;
    const int maxfn = max_frame_num(s), cur = sl->frame_num, cpn = field ? 2 * cur + 1 : cur;
    int me = -1;
    if (field && !sl->nonexist_marker) for (int i = 0; i < d->ndpb; i++)
        if (d->dpb[i].ref && !d->dpb[i].nonexist && d->dpb[i].surf == surf && d->dpb[i].frame_num == cur) me = i;
    int curMark = 1, curLt = 0, fn = cur;
    if (sl->idr) {
        if (me < 0) { for (int i = 0; i < d->ndpb; i++) { d->dpb[i].mark[0] = d->dpb[i].mark[1] = 0; upd(&d->dpb[i]); } }
        if (sl->long_term_reference_flag) { curMark = 2; curLt = 0; d->max_long_term_frame_idx = 0; }
        else if (me < 0) d->max_long_term_frame_idx = -1;
    } else if (sl->adaptive_ref_pic_marking_mode_flag) {
        for (int k = 0; k < sl->n_mmco; k++) {
            const H264Mmco *m = &sl->mmco[k];
            if (m->op == 1 || m->op == 3) {
                const int x = cpn - (m->difference_of_pic_nums_minus1 + 1);
                for (int i = 0; i < d->ndpb; i++) {
                    XeDecRef *r = &d->dpb[i]; const int w = fnwrap(r, cur, maxfn);
                    for (int p = 0; p < 2; p++) {
                        const bool hit = field ? (r->mark[p] == 1 && (p == par ? 2 * w + 1 : 2 * w) == x)
                                               : (p == 0 && r->mark[0] == 1 && r->mark[1] == 1 && w == x);
                        if (!hit) continue;
                        if (m->op == 1) { if (field) r->mark[p] = 0; else r->mark[0] = r->mark[1] = 0; }
                        else {
                            for (int j = 0; j < d->ndpb; j++) if (j != i && d->dpb[j].ref == 2 && d->dpb[j].long_term_frame_idx == m->long_term_frame_idx) unmark_long(&d->dpb[j]);
                            if (r->ref == 2 && r->long_term_frame_idx != m->long_term_frame_idx) unmark_long(r);
                            if (field) r->mark[p] = 2; else r->mark[0] = r->mark[1] = 2;
                            r->long_term_frame_idx = m->long_term_frame_idx;
                        }
                        upd(r);
                    }
                }
            } else if (m->op == 2) {
                for (int i = 0; i < d->ndpb; i++) {
                    XeDecRef *r = &d->dpb[i]; const int lt = r->long_term_frame_idx;
                    if (!field) { if (r->mark[0] == 2 && r->mark[1] == 2 && lt == m->long_term_pic_num) { r->mark[0] = r->mark[1] = 0; upd(r); } }
                    else for (int p = 0; p < 2; p++) if (r->mark[p] == 2 && (p == par ? 2 * lt + 1 : 2 * lt) == m->long_term_pic_num) { r->mark[p] = 0; upd(r); }
                }
            } else if (m->op == 4) {
                d->max_long_term_frame_idx = m->max_long_term_frame_idx_plus1 - 1;
                for (int i = 0; i < d->ndpb; i++) if (d->dpb[i].ref == 2 && d->dpb[i].long_term_frame_idx > d->max_long_term_frame_idx) unmark_long(&d->dpb[i]);
            } else if (m->op == 5) {
                for (int i = 0; i < d->ndpb; i++) { d->dpb[i].mark[0] = d->dpb[i].mark[1] = 0; upd(&d->dpb[i]); }
                d->max_long_term_frame_idx = -1; me = -1;
                fn = 0;
                const int mn = field ? (par ? bot : top) : (top < bot ? top : bot); top -= mn; bot -= mn;
            } else if (m->op == 6) {
                for (int i = 0; i < d->ndpb; i++) if (i != me && d->dpb[i].ref == 2 && d->dpb[i].long_term_frame_idx == m->long_term_frame_idx) unmark_long(&d->dpb[i]);
                curMark = 2; curLt = m->long_term_frame_idx;
            }
        }
    } else if (me < 0) {
        int ns = 0, nl = 0;
        for (int i = 0; i < d->ndpb; i++) { const XeDecRef *r = &d->dpb[i]; if (r->mark[0] == 1 || r->mark[1] == 1) ns++; else if (r->ref) nl++; }
        const int maxref = s->max_num_ref_frames > 0 ? s->max_num_ref_frames : 1;
        if (ns + nl >= maxref && ns > 0) {
            int best = -1, bw = 0;
            for (int i = 0; i < d->ndpb; i++) if (d->dpb[i].mark[0] == 1 || d->dpb[i].mark[1] == 1) {
                const int w = fnwrap(&d->dpb[i], cur, maxfn);
                if (best < 0 || w < bw) { best = i; bw = w; }
            }
            XeDecRef *r = &d->dpb[best]; for (int p = 0; p < 2; p++) if (r->mark[p] == 1) r->mark[p] = 0; upd(r);
        }
    }
    if (me >= 0) {
        XeDecRef *r = &d->dpb[me]; r->mark[par] = curMark; if (curMark == 2) r->long_term_frame_idx = curLt;
        if (par) r->bot_poc = bot; else r->top_poc = top;
        upd(r);
    } else {
        XeDecRef n = { .surf = surf, .frame_num = fn, .long_term_frame_idx = curLt, .top_poc = top, .bot_poc = bot, .fields = field, .nonexist = sl->nonexist_marker };
        if (field) n.mark[par] = curMark; else n.mark[0] = n.mark[1] = curMark;
        upd(&n);
        int slot = 0; while (slot < d->ndpb && d->dpb[slot].ref) slot++;
        if (slot < 16) { d->dpb[slot] = n; if (slot == d->ndpb) d->ndpb++; }
    }
    trim(d);
}

static void push_out(XeH264Dec *d, int surf, int top, int bot, int w, int h)
{
    if (d->nout < 4) d->out[d->nout++] = (XeDecOut){ surf, top, bot, w, h };
}
bool xeh264dec_pop(XeH264Dec *d)
{
    if (!d->nout) return false;
    const XeDecOut o = d->out[0];
    memmove(d->out, d->out + 1, sizeof d->out[0] * (size_t)--d->nout);
    d->cur_surf = o.surf; d->cur_top = o.top; d->cur_bot = o.bot; d->cur_w = o.w; d->cur_h = o.h;
    return true;
}
void xeh264dec_release(XeH264Dec *d, int surf) { if (surf >= 0 && surf < XEDEC_SURFACES) d->busy[surf] = false; }
static int complete_field(XeH264Dec *d)
{
    if (!d->fld.valid) return 0;
    d->fld.valid = false;
    push_out(d, d->fld.surf, d->fld.top, d->fld.bot, d->fld.w, d->fld.h);
    return 1;
}

// ---- one access unit through vkCmdDecodeVideoKHR ----
static int decode_pending(XeH264Dec *d)
{
    if (!d->auSlices) return 0;
    XeVk *v = d->vk;
    const H264Slice *sl = &d->auFirst;
    const H264Pps *pps = &d->params.pps[sl->pps_id]; const H264Sps *sps = &d->params.sps[pps->sps_id];
    const unsigned wmb = (unsigned)sps->pic_width_in_mbs_minus1 + 1, hmb = (unsigned)(sps->pic_height_in_map_units_minus1 + 1) * (2u - (unsigned)sps->frame_mbs_only_flag);
    if (wmb * 16 > v->maxExt.width || hmb * 16 > v->maxExt.height) { XERR("%ux%u is larger than the session", wmb * 16, hmb * 16); return -1; }
    const bool field = sl->field_pic_flag; const int par = sl->bottom_field_flag;
    if (field || !sps->frame_mbs_only_flag) { XERR("interlaced pictures are not supported yet"); return -1; }
    const bool second = field && d->fld.valid && d->fld.par != par && d->fld.frame_num == sl->frame_num && !(sl->idr && !d->fld.ref);
    int done = second ? 0 : complete_field(d);
    if (!sl->idr && !second && d->prev_ref_frame_num >= 0 && d->last_ref_surf >= 0) {
        const int maxfn = max_frame_num(sps);
        int fn = (d->prev_ref_frame_num + 1) % maxfn;
        if (sl->frame_num != d->prev_ref_frame_num && sl->frame_num != fn) {
            for (int k = 0; fn != sl->frame_num && k < maxfn; fn = (fn + 1) % maxfn, k++) {
                H264Slice ne = { 0 }; ne.frame_num = fn; ne.nal_ref_idc = 1; ne.nonexist_marker = 1;
                mark(d, sps, &ne, d->last_ref_surf, d->last_top, d->last_bot);
            }
        }
    }
    // a session that starts between key pictures has nothing to predict from: an error, as Apple's decoder answers, not a green
    // picture (issue 66). A recovery point is a start of its own: the stream fills the picture in over the next ones
    bool have_ref = false; for (int k = 0; k < d->ndpb; k++) if (d->dpb[k].ref && !d->dpb[k].nonexist) have_ref = true;
    if (!have_ref && !second && !sl->idr && sl->slice_type != 2 && !d->recovery) {
        d->auN = 0; d->auSlices = 0; XERR("no reference picture (the session starts between key pictures)"); return -1; }
    d->recovery = false;
    int top, bot; h264_poc(&d->poc, sps, sl, &top, &bot);
    int surf = second ? d->fld.surf : -1;
    for (int i = 0; i < XEDEC_SURFACES && surf < 0; i++) {
        bool used = d->busy[i];
        for (int k = 0; k < d->ndpb; k++) if (d->dpb[k].ref && d->dpb[k].surf == i) used = true;
        if (!used) surf = i;
    }
    if (surf < 0) { XERR("no free surface (the caller holds too many)"); return -1; }
    if (d->params_dirty && update_params(d)) return -1;

    // bitstream: the access unit with a start code before each slice, padded to the device's alignment
    VkDeviceSize range = (d->auN + v->bsSizeAlign - 1) / v->bsSizeAlign * v->bsSizeAlign;
    if (range > v->bsSize) { XERR("access unit too large"); return -1; }
    memcpy(v->bsCpu, d->au, d->auN); memset(v->bsCpu + d->auN, 0, (size_t)(range - d->auN));

    // the current picture and its references, each in the DPB slot of its surface
    const VkExtent2D ext = { wmb * 16, hmb * 16 };
    VkVideoPictureResourceInfoKHR res[XEDEC_SURFACES];
    for (int i = 0; i < XEDEC_SURFACES; i++)
        res[i] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, ext, 0, v->view[i] };
    StdVideoDecodeH264ReferenceInfo rinfo[17]; VkVideoDecodeH264DpbSlotInfoKHR rslot[17]; VkVideoReferenceSlotInfoKHR refs[17];
    int nref = 0;
    for (int i = 0; i < d->ndpb; i++) {
        const XeDecRef *r = &d->dpb[i];
        if (!r->ref || r->nonexist) continue;
        bool dup = false; for (int k = 0; k < nref; k++) if (refs[k].slotIndex == r->surf) dup = true;
        if (dup) continue;
        memset(&rinfo[nref], 0, sizeof rinfo[nref]);
        rinfo[nref].flags.used_for_long_term_reference = r->ref == 2;
        rinfo[nref].FrameNum = (uint16_t)(r->ref == 2 ? r->long_term_frame_idx : r->frame_num);
        rinfo[nref].PicOrderCnt[0] = r->top_poc; rinfo[nref].PicOrderCnt[1] = r->bot_poc;
        rslot[nref] = (VkVideoDecodeH264DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_DPB_SLOT_INFO_KHR, NULL, &rinfo[nref] };
        refs[nref] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &rslot[nref], r->surf, &res[r->surf] };
        nref++;
    }
    StdVideoDecodeH264ReferenceInfo cinfo = { 0 };
    cinfo.FrameNum = (uint16_t)sl->frame_num; cinfo.PicOrderCnt[0] = top; cinfo.PicOrderCnt[1] = bot;
    VkVideoDecodeH264DpbSlotInfoKHR cslot = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_DPB_SLOT_INFO_KHR, NULL, &cinfo };
    VkVideoReferenceSlotInfoKHR setup = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &cslot, surf, &res[surf] };
    // begin coding lists the references and the current picture's slot (-1: being activated by this decode)
    VkVideoReferenceSlotInfoKHR bslots[18]; memcpy(bslots, refs, sizeof refs[0] * (size_t)nref);
    bslots[nref] = setup; bslots[nref].slotIndex = -1;

    StdVideoDecodeH264PictureInfo pinfo = { 0 };
    pinfo.flags.IdrPicFlag = sl->idr; pinfo.flags.is_reference = sl->nal_ref_idc != 0;
    pinfo.seq_parameter_set_id = (uint8_t)pps->sps_id; pinfo.pic_parameter_set_id = (uint8_t)sl->pps_id;
    pinfo.frame_num = (uint16_t)sl->frame_num; pinfo.idr_pic_id = (uint16_t)sl->idr_pic_id;
    pinfo.PicOrderCnt[0] = top; pinfo.PicOrderCnt[1] = bot;
    VkVideoDecodeH264PictureInfoKHR h264pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PICTURE_INFO_KHR, NULL, &pinfo, (uint32_t)d->auSlices, d->auOff };
    VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &h264pic, 0, v->bs, 0, range, res[surf],
        &setup, (uint32_t)nref, refs };

    VkCommandBuffer cb = v->cbDec;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    if (v->layout[surf] != VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR)
        barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR,
                VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR | VK_ACCESS_2_VIDEO_DECODE_READ_BIT_KHR);
    VkVideoBeginCodingInfoKHR bci = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, v->session, v->params, (uint32_t)nref + 1, bslots };
    v->vkCmdBeginVideoCodingKHR(cb, &bci);
    if (!v->reset_done) {
        VkVideoCodingControlInfoKHR cc = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
        v->vkCmdControlVideoCodingKHR(cb, &cc);
        v->reset_done = true;
    }
    v->vkCmdDecodeVideoKHR(cb, &di);
    VkVideoEndCodingInfoKHR eci = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    v->vkCmdEndVideoCodingKHR(cb, &eci);
    VKCHK(v->vkEndCommandBuffer(cb));
    const double t0 = now_ms();
    if (submit_wait(v, v->qDec, cb)) return -1;
    d->engine_ms = now_ms() - t0;
    v->coded[surf] = ext;
    if (d->verbose)
        printf("  dec: surf %2d %c frame_num %3d POC %4d/%4d refs %d, %.2f ms\n", surf, "PBIps"[sl->slice_type], sl->frame_num, top, bot, nref, d->engine_ms);
    mark(d, sps, sl, surf, top, bot);
    if (sl->nal_ref_idc) { d->prev_ref_frame_num = sl->has_mmco5 ? 0 : sl->frame_num; d->last_ref_surf = surf; d->last_top = top; d->last_bot = bot; }
    d->busy[surf] = true; d->x0[surf] = sps->crop_x0; d->y0[surf] = sps->crop_y0;
    d->auN = 0; d->auSlices = 0;
    d->fld.valid = false;
    push_out(d, surf, top, bot, sps->width, sps->height);
    return done + 1;
}

int xeh264dec_flush(XeH264Dec *d)
{
    const int r = decode_pending(d);
    return r < 0 ? r : r + complete_field(d);
}

int xeh264dec_nal(XeH264Dec *d, const uint8_t *nal, size_t len)
{
    if (!len) return 0;
    const int t = nal[0] & 31;
    if (t == H264_NAL_SLICE || t == H264_NAL_IDR) {
        H264Slice s;
        const int pr = h264_parse_slice_header(&d->params, nal, len, &s);
        if (pr) { XERR("slice header parse failed (%d)", pr); return -1; }
        if (s.slice_type == 3 || s.slice_type == 4) { XERR("SP / SI slices are not supported"); return -1; }
        int r = 0;
        if (s.redundant_pic_cnt > 0) return 0;
        if (d->auSlices && h264_new_picture(&d->params, &d->auLast, &s)) r = decode_pending(d);
        if (r < 0) return r;
        if (!d->auSlices) d->auFirst = s;
        d->auLast = s;
        if (d->auSlices >= 1024 || d->auN + len + 3 > d->auCap) { XERR("access unit too large"); return -1; }
        d->auOff[d->auSlices++] = (uint32_t)d->auN;
        d->au[d->auN++] = 0; d->au[d->auN++] = 0; d->au[d->auN++] = 1; memcpy(d->au + d->auN, nal, len); d->auN += len;
        return r;
    }
    int r = (t == H264_NAL_SPS || t == H264_NAL_PPS || t == H264_NAL_AUD || t == H264_NAL_SEI || t == H264_NAL_EOSEQ) ? decode_pending(d) : 0;
    if (t == H264_NAL_SPS) { if (!h264_parse_sps(&d->params, nal, len)) d->params_dirty = true; }
    else if (t == H264_NAL_PPS) { if (!h264_parse_pps(&d->params, nal, len)) d->params_dirty = true; }
    else if (t == H264_NAL_SEI && h264_sei_recovery(nal, len)) d->recovery = true;
    return r;
}

// ---- read back: the decoded picture to a host buffer on the transfer queue, then cropped into the caller's planes ----
int xeh264dec_read_nv12(XeH264Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h)
{
    XeVk *v = d->vk;
    if (surf < 0 || surf >= XEDEC_SURFACES) return -1;
    const VkExtent2D e = v->coded[surf];
    VkCommandBuffer cb = v->cbXfer;
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy c[2] = {
        { 0, e.width, e.height, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { e.width, e.height, 1 } },
        { (VkDeviceSize)e.width * e.height, e.width / 2, e.height / 2, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { e.width / 2, e.height / 2, 1 } } };
    const int x0 = d->x0[surf] & ~1, y0 = d->y0[surf] & ~1;
    const VkBuffer to = xehost_target(&v->host, y, ystride, uv, uvstride, (unsigned)x0, (unsigned)y0, w, h, 1, c);
    v->vkCmdCopyImageToBuffer(cb, v->img[surf], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to ? to : v->rd, 2, c);
    barrier(v, cb, surf, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    VKCHK(v->vkEndCommandBuffer(cb));
    if (submit_wait(v, v->qXfer, cb)) return -1;
    if (to) return 0;
    for (unsigned r = 0; r < h; r++) memcpy(y + r * ystride, v->rdCpu + (size_t)(y0 + (int)r) * e.width + x0, w);
    const uint8_t *cp = v->rdCpu + (size_t)e.width * e.height;
    for (unsigned r = 0; r < h / 2; r++) memcpy(uv + r * uvstride, cp + (size_t)(y0 / 2 + (int)r) * e.width + x0, w);
    return 0;
}

int xeh264dec_open(XeH264Dec *d, unsigned maxW, unsigned maxH)
{
    memset(d, 0, sizeof *d);
    d->vk = calloc(1, sizeof *d->vk);
    d->auCap = 4u << 20; d->au = malloc(d->auCap);
    d->max_long_term_frame_idx = -1; d->prev_ref_frame_num = -1; d->last_ref_surf = -1;
    if (!d->vk || !d->au || vk_open(d->vk, maxW, maxH)) { xeh264dec_close(d); return -1; }
    return 0;
}

void xeh264dec_close(XeH264Dec *d)
{
    XeVk *v = d->vk;
    if (v) {
        if (v->dev) { v->vkDeviceWaitIdle(v->dev); xehost_close(&v->host); v->vkDestroyDevice(v->dev, NULL); }   // frees the session, images and memory with it
        if (v->inst && v->vkDestroyInstance) v->vkDestroyInstance(v->inst, NULL);
        free(v);
    }
    free(d->au);
    memset(d, 0, sizeof *d);
}
