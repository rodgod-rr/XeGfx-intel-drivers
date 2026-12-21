// xeenc.c: see xeenc.h.
#include "xeenc.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void (*xeenc_log)(const char *msg);
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xeenc_log) xeenc_log(e_); else fprintf(stderr, "xeenc: %s\n", e_); } while (0)
#define VKCHK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { XERR("%s = %d (line %d)", #x, r_, __LINE__); return -1; } } while (0)
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

#define IFUNCS(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceVideoCapabilitiesKHR) X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkDestroyInstance)
#define DFUNCS(X) X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkQueueSubmit) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkCreateBuffer) \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) \
    X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) X(vkCreateVideoSessionKHR) \
    X(vkGetVideoSessionMemoryRequirementsKHR) X(vkBindVideoSessionMemoryKHR) X(vkCreateVideoSessionParametersKHR) \
    X(vkDestroyVideoSessionParametersKHR) X(vkDestroyVideoSessionKHR) X(vkGetEncodedVideoSessionParametersKHR) \
    X(vkCmdBeginVideoCodingKHR) X(vkCmdEndVideoCodingKHR) X(vkCmdControlVideoCodingKHR) X(vkCmdEncodeVideoKHR) \
    X(vkCmdPipelineBarrier2) X(vkCmdCopyBufferToImage) X(vkCreateQueryPool) X(vkCmdResetQueryPool) X(vkCmdBeginQuery) \
    X(vkCmdEndQuery) X(vkGetQueryPoolResults) X(vkDeviceWaitIdle) X(vkDestroyDevice) X(vkDestroyBuffer) X(vkDestroyImage) \
    X(vkDestroyImageView) X(vkDestroyCommandPool) X(vkDestroyFence) X(vkDestroySemaphore) X(vkDestroyQueryPool)

enum { NDPB = 2, SRC = NDPB, NIMG };   // two reference pictures, used in turn, and the input picture

struct XeEnc {
    XeEncCfg c;
#define X(f) PFN_##f f;
    IFUNCS(X) DFUNCS(X)
#undef X
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev;
    uint32_t qfEnc, qfXfer; VkQueue qEnc, qXfer;
    VkCommandPool poolEnc, poolXfer; VkCommandBuffer cbEnc, cbXfer; VkFence fence; VkSemaphore sem; VkQueryPool query;
    VkVideoEncodeH264ProfileInfoKHR p264; VkVideoEncodeH265ProfileInfoKHR p265;
    VkVideoProfileInfoKHR prof; VkVideoProfileListInfoKHR profList;
    VkVideoSessionKHR session; VkVideoSessionParametersKHR params;
    VkExtensionProperties stdHeader;
    VkFormat fmt; unsigned bps;
    unsigned cw, ch, aw, ah;     // coded size (in the bitstream), allocated size
    VkImage img[NIMG]; VkImageView view[NIMG]; VkImageLayout layout[NIMG];
    VkBuffer up, bs; uint8_t *upCpu, *bsCpu; VkDeviceSize bsSize;
    VkDeviceMemory mem[80]; int nmem;
    uint8_t hdr[1024]; size_t hdrLen;
    bool started, rateChanged;
    unsigned sinceIdr, idrId; int cur;   // cur: DPB slot of the next picture
};

static int mem_type(XeEnc *v, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp; v->vkGetPhysicalDeviceMemoryProperties(v->pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}
static int alloc_mem(XeEnc *v, const VkMemoryRequirements *r, VkMemoryPropertyFlags want, VkMemoryPropertyFlags fallback, VkDeviceMemory *m)
{
    int t = mem_type(v, r->memoryTypeBits, want);
    if (t < 0) t = mem_type(v, r->memoryTypeBits, fallback);
    if (t < 0 || v->nmem == 80) { XERR("no memory type for %x", r->memoryTypeBits); return -1; }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r->size, (uint32_t)t };
    VKCHK(v->vkAllocateMemory(v->dev, &ai, NULL, m)); v->mem[v->nmem++] = *m;
    return 0;
}
static int make_buffer(XeEnc *v, VkDeviceSize size, VkBufferUsageFlags use, const void *next, VkBuffer *b, uint8_t **cpu)
{
    const VkMemoryPropertyFlags hc = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, next, 0, size, use, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    VKCHK(v->vkCreateBuffer(v->dev, &bi, NULL, b));
    VkMemoryRequirements r; v->vkGetBufferMemoryRequirements(v->dev, *b, &r);
    VkDeviceMemory m; if (alloc_mem(v, &r, hc | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, hc, &m)) return -1;
    VKCHK(v->vkBindBufferMemory(v->dev, *b, m, 0));
    VKCHK(v->vkMapMemory(v->dev, m, 0, VK_WHOLE_SIZE, 0, (void **)cpu));
    return 0;
}

static int open_instance(XeEnc *v)
{
    const char *dbg = getenv("ANV_DEBUG");   // Mesa keeps video encoding behind this (ours turns it on, see anv_instance.c)
    if (!dbg || !strstr(dbg, "video-encode")) {
        char b[256]; snprintf(b, sizeof b, "%s%svideo-encode", dbg ? dbg : "", dbg && *dbg ? "," : "");
        setenv("ANV_DEBUG", b, 1);
    }
    // the driver itself, not the loader: a sandboxed process (VTEncoderXPCService) has no VK_ICD_FILENAMES
    const char *lp = getenv("XEVIDEO_ANV") ? getenv("XEVIDEO_ANV") : "/Library/GPUBundles/nvmtl-xe/libvulkan_intel.dylib";
    void *lib = dlopen(lp, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { XERR("%s", dlerror()); return -1; }
    PFN_vkGetInstanceProcAddr g = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
    PFN_vkCreateInstance ci = g ? (PFN_vkCreateInstance)g(NULL, "vkCreateInstance") : NULL;
    if (!ci) { XERR("%s is not a Vulkan driver", lp); return -1; }
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "xeenc", 1, NULL, 0, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 0, NULL };
    VKCHK(ci(&ic, NULL, &v->inst));
#define X(f) if (!(v->f = (PFN_##f)g(v->inst, #f))) { XERR("no %s", #f); return -1; }
    IFUNCS(X)
#undef X
    uint32_t n = 4; VkPhysicalDevice pds[4];
    if (v->vkEnumeratePhysicalDevices(v->inst, &n, pds) < 0 || !n) { XERR("no Vulkan device"); return -1; }
    v->pd = pds[0];
    uint32_t qn = 16; VkQueueFamilyProperties qf[16]; v->vkGetPhysicalDeviceQueueFamilyProperties(v->pd, &qn, qf);
    v->qfEnc = v->qfXfer = UINT32_MAX;
    for (uint32_t i = 0; i < qn; i++) {
        if ((qf[i].queueFlags & VK_QUEUE_VIDEO_ENCODE_BIT_KHR) && v->qfEnc == UINT32_MAX) v->qfEnc = i;
        if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && v->qfXfer == UINT32_MAX) v->qfXfer = i;
    }
    if (v->qfEnc == UINT32_MAX || v->qfXfer == UINT32_MAX) { XERR("the device has no video encode queue"); return -1; }
    return 0;
}

// ---- rate control, chained to the coding control and to every begin (the session's state must be restated) ----
typedef struct {
    VkVideoEncodeRateControlInfoKHR rc; VkVideoEncodeRateControlLayerInfoKHR l;
    VkVideoEncodeH264RateControlInfoKHR r4; VkVideoEncodeH265RateControlInfoKHR r5;
    VkVideoEncodeH264RateControlLayerInfoKHR l4; VkVideoEncodeH265RateControlLayerInfoKHR l5;
} Rate;
static void rate_fill(XeEnc *v, Rate *r)
{
    memset(r, 0, sizeof *r);
    r->rc.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_INFO_KHR;
    if (v->c.rc == XEENC_CQP) { r->rc.rateControlMode = VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR; return; }
    const uint32_t gop = v->c.gop ? v->c.gop : UINT32_MAX;
    r->rc.rateControlMode = v->c.rc == XEENC_CBR ? VK_VIDEO_ENCODE_RATE_CONTROL_MODE_CBR_BIT_KHR : VK_VIDEO_ENCODE_RATE_CONTROL_MODE_VBR_BIT_KHR;
    r->rc.layerCount = 1; r->rc.pLayers = &r->l; r->rc.virtualBufferSizeInMs = 1000; r->rc.initialVirtualBufferSizeInMs = 500;
    r->l.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_LAYER_INFO_KHR;
    r->l.averageBitrate = v->c.bitrate;
    r->l.maxBitrate = v->c.rc == XEENC_CBR || v->c.maxBitrate < v->c.bitrate ? v->c.bitrate : v->c.maxBitrate;
    r->l.frameRateNumerator = v->c.fpsNum; r->l.frameRateDenominator = v->c.fpsDen;
    if (v->c.codec == XEENC_H264) {
        r->r4 = (VkVideoEncodeH264RateControlInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_RATE_CONTROL_INFO_KHR, NULL,
            VK_VIDEO_ENCODE_H264_RATE_CONTROL_REGULAR_GOP_BIT_KHR | VK_VIDEO_ENCODE_H264_RATE_CONTROL_REFERENCE_PATTERN_FLAT_BIT_KHR, gop, gop, 0, 1 };
        r->l4.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_RATE_CONTROL_LAYER_INFO_KHR;
        r->rc.pNext = &r->r4; r->l.pNext = &r->l4;
    } else {
        r->r5 = (VkVideoEncodeH265RateControlInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_RATE_CONTROL_INFO_KHR, NULL,
            VK_VIDEO_ENCODE_H265_RATE_CONTROL_REGULAR_GOP_BIT_KHR | VK_VIDEO_ENCODE_H265_RATE_CONTROL_REFERENCE_PATTERN_FLAT_BIT_KHR, gop, gop, 0, 1 };
        r->l5.sType = VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_RATE_CONTROL_LAYER_INFO_KHR;
        r->rc.pNext = &r->r5; r->l.pNext = &r->l5;
    }
}

// ---- parameter sets ----
static int make_params(XeEnc *v)
{
    const XeEncCfg *c = &v->c;
    const bool colour = c->primaries != 2 || c->transfer != 2 || c->matrix != 2 || c->fullRange;
    const double rate = (double)c->fpsNum / c->fpsDen, samples = (double)v->cw * v->ch, br = c->rc == XEENC_CQP ? 0 : c->maxBitrate > c->bitrate ? c->maxBitrate : c->bitrate;
    VkVideoSessionParametersCreateInfoKHR pi = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 0, VK_NULL_HANDLE, v->session };
    VkVideoEncodeSessionParametersGetInfoKHR gi = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_GET_INFO_KHR };
    if (c->codec == XEENC_H264) {
        static const struct { double mbs, fs, br; StdVideoH264LevelIdc l; } lv[] = {
            { 40500, 1620, 12.5e6, STD_VIDEO_H264_LEVEL_IDC_3_0 }, { 108000, 3600, 17.5e6, STD_VIDEO_H264_LEVEL_IDC_3_1 },
            { 245760, 8192, 25e6, STD_VIDEO_H264_LEVEL_IDC_4_0 }, { 522240, 8704, 62.5e6, STD_VIDEO_H264_LEVEL_IDC_4_2 },
            { 589824, 22080, 168e6, STD_VIDEO_H264_LEVEL_IDC_5_0 }, { 1e12, 1e12, 1e12, STD_VIDEO_H264_LEVEL_IDC_5_1 } };
        int l = 0; while (samples / 256 * rate > lv[l].mbs || samples / 256 > lv[l].fs || br > lv[l].br) l++;
        StdVideoH264SequenceParameterSetVui vui = { 0 };
        vui.flags.video_signal_type_present_flag = colour; vui.flags.video_full_range_flag = c->fullRange;
        vui.flags.color_description_present_flag = colour; vui.video_format = 5;
        vui.colour_primaries = c->primaries; vui.transfer_characteristics = c->transfer; vui.matrix_coefficients = c->matrix;
        vui.flags.timing_info_present_flag = 1; vui.num_units_in_tick = c->fpsDen; vui.time_scale = c->fpsNum * 2;
        vui.flags.bitstream_restriction_flag = 1; vui.max_num_reorder_frames = 0; vui.max_dec_frame_buffering = 1;
        StdVideoH264SequenceParameterSet sps = { 0 };
        sps.flags.frame_mbs_only_flag = 1; sps.flags.direct_8x8_inference_flag = 1; sps.flags.vui_parameters_present_flag = 1;
        sps.flags.frame_cropping_flag = v->cw != c->w || v->ch != c->h;
        sps.frame_crop_right_offset = (v->cw - c->w) / 2; sps.frame_crop_bottom_offset = (v->ch - c->h) / 2;
        sps.profile_idc = v->p264.stdProfileIdc;
        if (c->h264Profile == 66) sps.flags.constraint_set0_flag = sps.flags.constraint_set1_flag = 1;
        sps.level_idc = lv[l].l; sps.chroma_format_idc = STD_VIDEO_H264_CHROMA_FORMAT_IDC_420;
        sps.log2_max_frame_num_minus4 = 4; sps.pic_order_cnt_type = STD_VIDEO_H264_POC_TYPE_0; sps.log2_max_pic_order_cnt_lsb_minus4 = 4;
        sps.max_num_ref_frames = 1; sps.pic_width_in_mbs_minus1 = v->cw / 16 - 1; sps.pic_height_in_map_units_minus1 = v->ch / 16 - 1;
        sps.pSequenceParameterSetVui = &vui;
        StdVideoH264PictureParameterSet pps = { 0 };
        pps.flags.transform_8x8_mode_flag = sps.profile_idc == STD_VIDEO_H264_PROFILE_IDC_HIGH;
        pps.flags.entropy_coding_mode_flag = !c->cavlc && c->h264Profile != 66; pps.flags.deblocking_filter_control_present_flag = 1;
        VkVideoEncodeH264SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &sps, 1, &pps };
        VkVideoEncodeH264SessionParametersCreateInfoKHR ci = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, &add };
        pi.pNext = &ci;
        VKCHK(v->vkCreateVideoSessionParametersKHR(v->dev, &pi, NULL, &v->params));
        VkVideoEncodeH264SessionParametersGetInfoKHR g4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_GET_INFO_KHR, NULL, VK_TRUE, VK_TRUE, 0, 0 };
        gi.pNext = &g4; gi.videoSessionParameters = v->params; v->hdrLen = sizeof v->hdr;
        VKCHK(v->vkGetEncodedVideoSessionParametersKHR(v->dev, &gi, NULL, &v->hdrLen, v->hdr));
    } else {
        static const struct { double sr, ps, br; StdVideoH265LevelIdc l; } lv[] = {
            { 33177600, 983040, 10e6, STD_VIDEO_H265_LEVEL_IDC_3_1 }, { 66846720, 2228224, 12e6, STD_VIDEO_H265_LEVEL_IDC_4_0 },
            { 133693440, 2228224, 20e6, STD_VIDEO_H265_LEVEL_IDC_4_1 }, { 267386880, 8912896, 25e6, STD_VIDEO_H265_LEVEL_IDC_5_0 },
            { 1e12, 1e12, 1e12, STD_VIDEO_H265_LEVEL_IDC_5_1 } };
        int l = 0; while (samples * rate > lv[l].sr || samples > lv[l].ps || br > lv[l].br) l++;
        const bool ten = c->bitDepth == 10;
        StdVideoH265ProfileTierLevel ptl = { 0 };
        ptl.flags.general_progressive_source_flag = 1; ptl.flags.general_frame_only_constraint_flag = 1;
        ptl.general_profile_idc = ten ? STD_VIDEO_H265_PROFILE_IDC_MAIN_10 : STD_VIDEO_H265_PROFILE_IDC_MAIN; ptl.general_level_idc = lv[l].l;
        StdVideoH265DecPicBufMgr mgr = { 0 }; mgr.max_dec_pic_buffering_minus1[0] = 1;
        StdVideoH265VideoParameterSet vps = { 0 };
        vps.flags.vps_temporal_id_nesting_flag = 1; vps.flags.vps_sub_layer_ordering_info_present_flag = 1;
        vps.pDecPicBufMgr = &mgr; vps.pProfileTierLevel = &ptl;
        StdVideoH265SequenceParameterSetVui vui = { 0 };
        vui.flags.video_signal_type_present_flag = colour; vui.flags.video_full_range_flag = c->fullRange;
        vui.flags.colour_description_present_flag = colour; vui.video_format = 5;
        vui.colour_primaries = c->primaries; vui.transfer_characteristics = c->transfer; vui.matrix_coeffs = c->matrix;
        vui.flags.vui_timing_info_present_flag = 1; vui.vui_num_units_in_tick = c->fpsDen; vui.vui_time_scale = c->fpsNum;
        StdVideoH265ShortTermRefPicSet rps = { 0 }; rps.num_negative_pics = 1; rps.used_by_curr_pic_s0_flag = 1;
        StdVideoH265SequenceParameterSet sps = { 0 };
        sps.flags.sps_temporal_id_nesting_flag = 1; sps.flags.sps_sub_layer_ordering_info_present_flag = 1;
        sps.flags.sample_adaptive_offset_enabled_flag = 1; sps.flags.vui_parameters_present_flag = 1; sps.flags.amp_enabled_flag = 1;
        sps.flags.conformance_window_flag = v->cw != c->w || v->ch != c->h;
        sps.conf_win_right_offset = (v->cw - c->w) / 2; sps.conf_win_bottom_offset = (v->ch - c->h) / 2;
        sps.chroma_format_idc = STD_VIDEO_H265_CHROMA_FORMAT_IDC_420; sps.pic_width_in_luma_samples = v->cw; sps.pic_height_in_luma_samples = v->ch;
        sps.bit_depth_luma_minus8 = sps.bit_depth_chroma_minus8 = ten ? 2 : 0; sps.log2_max_pic_order_cnt_lsb_minus4 = 4;
        sps.log2_diff_max_min_luma_coding_block_size = 3; sps.log2_diff_max_min_luma_transform_block_size = 3;
        sps.max_transform_hierarchy_depth_inter = sps.max_transform_hierarchy_depth_intra = 2; sps.num_short_term_ref_pic_sets = 1;
        sps.pProfileTierLevel = &ptl; sps.pDecPicBufMgr = &mgr; sps.pShortTermRefPicSet = &rps; sps.pSequenceParameterSetVui = &vui;
        StdVideoH265PictureParameterSet pps = { 0 };
        pps.flags.cu_qp_delta_enabled_flag = 1; pps.flags.pps_loop_filter_across_slices_enabled_flag = 1;
        VkVideoEncodeH265SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &vps, 1, &sps, 1, &pps };
        VkVideoEncodeH265SessionParametersCreateInfoKHR ci = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, 1, &add };
        pi.pNext = &ci;
        VKCHK(v->vkCreateVideoSessionParametersKHR(v->dev, &pi, NULL, &v->params));
        VkVideoEncodeH265SessionParametersGetInfoKHR g5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_GET_INFO_KHR, NULL, VK_TRUE, VK_TRUE, VK_TRUE, 0, 0, 0 };
        gi.pNext = &g5; gi.videoSessionParameters = v->params; v->hdrLen = sizeof v->hdr;
        VKCHK(v->vkGetEncodedVideoSessionParametersKHR(v->dev, &gi, NULL, &v->hdrLen, v->hdr));
    }
    return 0;
}

static int open_enc(XeEnc *v)
{
    const XeEncCfg *c = &v->c;
    const bool hevc = c->codec == XEENC_HEVC, ten = c->bitDepth == 10;
    if ((c->w | c->h) & 1 || !c->w || !c->h || !c->fpsNum || !c->fpsDen || (ten && !hevc) || (c->bitDepth != 8 && !ten)) { XERR("unsupported settings"); return -1; }
    if (open_instance(v)) return -1;
    v->bps = ten ? 2 : 1;
    v->fmt = ten ? VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16 : VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    v->p264 = (VkVideoEncodeH264ProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PROFILE_INFO_KHR, NULL,
        c->h264Profile == 66 ? STD_VIDEO_H264_PROFILE_IDC_BASELINE : c->h264Profile == 77 ? STD_VIDEO_H264_PROFILE_IDC_MAIN : STD_VIDEO_H264_PROFILE_IDC_HIGH };
    v->p265 = (VkVideoEncodeH265ProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_PROFILE_INFO_KHR, NULL, ten ? STD_VIDEO_H265_PROFILE_IDC_MAIN_10 : STD_VIDEO_H265_PROFILE_IDC_MAIN };
    const VkVideoComponentBitDepthFlagBitsKHR depth = ten ? VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
    v->prof = (VkVideoProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, hevc ? (void *)&v->p265 : (void *)&v->p264,
        hevc ? VK_VIDEO_CODEC_OPERATION_ENCODE_H265_BIT_KHR : VK_VIDEO_CODEC_OPERATION_ENCODE_H264_BIT_KHR, VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, depth, depth };
    v->profList = (VkVideoProfileListInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &v->prof };
    VkVideoEncodeH264CapabilitiesKHR c4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_CAPABILITIES_KHR };
    VkVideoEncodeH265CapabilitiesKHR c5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_CAPABILITIES_KHR };
    VkVideoEncodeCapabilitiesKHR ec = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_CAPABILITIES_KHR, hevc ? (void *)&c5 : (void *)&c4 };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &ec };
    VKCHK(v->vkGetPhysicalDeviceVideoCapabilitiesKHR(v->pd, &v->prof, &caps));
    v->stdHeader = caps.stdHeaderVersion;
    if (c->rc != XEENC_CQP && !(ec.rateControlModes & VK_VIDEO_ENCODE_RATE_CONTROL_MODE_CBR_BIT_KHR)) {
        XERR("no HuC rate control on this device: constant QP"); v->c.rc = XEENC_CQP; if (!v->c.qp) v->c.qp = 26;
    }
    if (v->c.rc == XEENC_CQP && (c->qp < 10 || c->qp > 51)) { XERR("QP %d out of 10...51", c->qp); return -1; }
    if (v->c.rc != XEENC_CQP && (c->bitrate < 1000 || c->bitrate > ec.maxBitrate)) { XERR("bit rate %u not supported", c->bitrate); return -1; }
    const unsigned ca = hevc ? 8 : 16;    // the smallest coding block, or a macroblock
    v->cw = (c->w + ca - 1) / ca * ca; v->ch = (c->h + ca - 1) / ca * ca;
    v->aw = (c->w + 63) & ~63u; v->ah = (c->h + 63) & ~63u;
    if (v->aw > caps.maxCodedExtent.width || v->ah > caps.maxCodedExtent.height || c->w < 128 || c->h < 128) { XERR("%ux%u not supported", c->w, c->h); return -1; }

    const float pr = 1.0f;
    VkDeviceQueueCreateInfo qci[2] = { { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfEnc, 1, &pr },
        { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, v->qfXfer, 1, &pr } };
    const char *ext[] = { "VK_KHR_video_queue", "VK_KHR_video_encode_queue", hevc ? "VK_KHR_video_encode_h265" : "VK_KHR_video_encode_h264" };
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES }; f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f13 }; f11.samplerYcbcrConversion = VK_TRUE;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f11, 0, 2, qci, 0, NULL, 3, ext, NULL };
    VKCHK(v->vkCreateDevice(v->pd, &dci, NULL, &v->dev));
#define X(f) if (!(v->f = (PFN_##f)v->vkGetDeviceProcAddr(v->dev, #f))) { XERR("no %s", #f); return -1; }
    DFUNCS(X)
#undef X
    v->vkGetDeviceQueue(v->dev, v->qfEnc, 0, &v->qEnc); v->vkGetDeviceQueue(v->dev, v->qfXfer, 0, &v->qXfer);
    for (int i = 0; i < 2; i++) {
        VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, i ? v->qfXfer : v->qfEnc };
        VKCHK(v->vkCreateCommandPool(v->dev, &pci, NULL, i ? &v->poolXfer : &v->poolEnc));
        VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, i ? v->poolXfer : v->poolEnc, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
        VKCHK(v->vkAllocateCommandBuffers(v->dev, &cai, i ? &v->cbXfer : &v->cbEnc));
    }
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VKCHK(v->vkCreateFence(v->dev, &fci, NULL, &v->fence));
    VkSemaphoreCreateInfo smi = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VKCHK(v->vkCreateSemaphore(v->dev, &smi, NULL, &v->sem));
    VkQueryPoolVideoEncodeFeedbackCreateInfoKHR fb = { VK_STRUCTURE_TYPE_QUERY_POOL_VIDEO_ENCODE_FEEDBACK_CREATE_INFO_KHR, &v->prof,
        VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR | VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR };
    VkQueryPoolCreateInfo qpi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, &fb, 0, VK_QUERY_TYPE_VIDEO_ENCODE_FEEDBACK_KHR, 1, 0 };
    VKCHK(v->vkCreateQueryPool(v->dev, &qpi, NULL, &v->query));

    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, v->qfEnc, 0, &v->prof, v->fmt, { v->aw, v->ah }, v->fmt, NDPB, 1, &v->stdHeader };
    VKCHK(v->vkCreateVideoSessionKHR(v->dev, &sci, NULL, &v->session));
    uint32_t mn = 0; v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, NULL);
    VkVideoSessionMemoryRequirementsKHR mr[64]; VkBindVideoSessionMemoryInfoKHR bi[64];
    if (mn > 64) { XERR("%u session memory bindings", mn); return -1; }
    for (uint32_t i = 0; i < mn; i++) mr[i] = (VkVideoSessionMemoryRequirementsKHR){ VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR };
    v->vkGetVideoSessionMemoryRequirementsKHR(v->dev, v->session, &mn, mr);
    for (uint32_t i = 0; i < mn; i++) {
        VkDeviceMemory m; if (alloc_mem(v, &mr[i].memoryRequirements, 0, 0, &m)) return -1;
        bi[i] = (VkBindVideoSessionMemoryInfoKHR){ VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR, NULL, mr[i].memoryBindIndex, m, 0, mr[i].memoryRequirements.size };
    }
    if (mn) VKCHK(v->vkBindVideoSessionMemoryKHR(v->dev, v->session, mn, bi));
    if (make_params(v)) return -1;

    const uint32_t fams[2] = { v->qfEnc, v->qfXfer };
    for (int i = 0; i < NIMG; i++) {
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &v->profList, 0, VK_IMAGE_TYPE_2D, v->fmt, { v->aw, v->ah, 1 }, 1, 1,
            VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, i == SRC ? VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT : VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR,
            i == SRC ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE, i == SRC ? 2u : 0u, fams, VK_IMAGE_LAYOUT_UNDEFINED };
        VKCHK(v->vkCreateImage(v->dev, &ici, NULL, &v->img[i]));
        VkMemoryRequirements r; v->vkGetImageMemoryRequirements(v->dev, v->img[i], &r);
        VkDeviceMemory m; if (alloc_mem(v, &r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &m)) return -1;
        VKCHK(v->vkBindImageMemory(v->dev, v->img[i], m, 0));
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, v->img[i], VK_IMAGE_VIEW_TYPE_2D, v->fmt, { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VKCHK(v->vkCreateImageView(v->dev, &vci, NULL, &v->view[i]));
    }
    if (make_buffer(v, (VkDeviceSize)v->aw * v->ah * 3 / 2 * v->bps, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, NULL, &v->up, &v->upCpu)) return -1;
    // a coded picture can be larger than the raw one (noise at a low QP): room for twice as much
    v->bsSize = ((VkDeviceSize)v->aw * v->ah * 3 * v->bps + (1u << 20)) & ~(VkDeviceSize)4095;
    return make_buffer(v, v->bsSize, VK_BUFFER_USAGE_VIDEO_ENCODE_DST_BIT_KHR, &v->profList, &v->bs, &v->bsCpu);
}

XeEnc *xeenc_open(const XeEncCfg *c)
{
    XeEnc *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->c = *c;
    if (open_enc(v)) { xeenc_close(v); return NULL; }
    return v;
}

void xeenc_close(XeEnc *v)
{
    if (!v) return;
    if (v->dev && v->vkDestroyDevice) {
        v->vkDeviceWaitIdle(v->dev);
        if (v->params) v->vkDestroyVideoSessionParametersKHR(v->dev, v->params, NULL);
        if (v->session) v->vkDestroyVideoSessionKHR(v->dev, v->session, NULL);
        for (int i = 0; i < NIMG; i++) { if (v->view[i]) v->vkDestroyImageView(v->dev, v->view[i], NULL); if (v->img[i]) v->vkDestroyImage(v->dev, v->img[i], NULL); }
        if (v->up) v->vkDestroyBuffer(v->dev, v->up, NULL);
        if (v->bs) v->vkDestroyBuffer(v->dev, v->bs, NULL);
        for (int i = 0; i < v->nmem; i++) v->vkFreeMemory(v->dev, v->mem[i], NULL);
        if (v->query) v->vkDestroyQueryPool(v->dev, v->query, NULL);
        if (v->fence) v->vkDestroyFence(v->dev, v->fence, NULL);
        if (v->sem) v->vkDestroySemaphore(v->dev, v->sem, NULL);
        if (v->poolEnc) v->vkDestroyCommandPool(v->dev, v->poolEnc, NULL);
        if (v->poolXfer) v->vkDestroyCommandPool(v->dev, v->poolXfer, NULL);
        v->vkDestroyDevice(v->dev, NULL);
    }
    if (v->inst && v->vkDestroyInstance) v->vkDestroyInstance(v->inst, NULL);
    free(v);
}

const uint8_t *xeenc_headers(XeEnc *v, size_t *len) { *len = v->hdrLen; return v->hdr; }
void xeenc_set_rate(XeEnc *v, uint32_t bitrate, uint32_t maxBitrate, unsigned fpsNum, unsigned fpsDen)
{
    XeEncCfg *c = &v->c;
    if (!fpsNum || !fpsDen) { fpsNum = c->fpsNum; fpsDen = c->fpsDen; }
    if (c->rc == XEENC_CQP || bitrate < 1000) return;
    if (c->bitrate == bitrate && c->maxBitrate == maxBitrate && c->fpsNum == fpsNum && c->fpsDen == fpsDen) return;
    c->bitrate = bitrate; c->maxBitrate = maxBitrate; c->fpsNum = fpsNum; c->fpsDen = fpsDen; v->rateChanged = true;
}

static void barrier(XeEnc *v, VkCommandBuffer cb, int i, VkImageLayout to, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL, ss, sa, ds, da, v->layout[i], to,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, v->img[i], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    v->vkCmdPipelineBarrier2(cb, &di); v->layout[i] = to;
}
// Copies a plane into the upload buffer, repeating the last column and row up to the allocated size.
static void put_plane(uint8_t *d, size_t ds, const uint8_t *s, size_t ss, size_t wb, unsigned h, unsigned ah, unsigned px)
{
    for (unsigned r = 0; r < h; r++) {
        uint8_t *o = d + r * ds; memcpy(o, s + r * ss, wb);
        for (size_t x = wb; x < ds; x += px) memcpy(o + x, o + wb - px, px);
    }
    for (unsigned r = h; r < ah; r++) memcpy(d + r * ds, d + (h - 1) * ds, ds);
}

int xeenc_frame(XeEnc *v, const uint8_t *y, size_t ystride, const uint8_t *uv, size_t uvstride, bool forceIdr,
                const uint8_t **out, size_t *len, bool *isIdr, double *ms)
{
    const XeEncCfg *c = &v->c;
    const bool idr = !v->started || forceIdr || (c->gop && v->sinceIdr >= c->gop);
    const double t0 = now_ms();
    if (idr) { v->sinceIdr = 0; if (v->started) v->idrId ^= 1; }
    const size_t row = (size_t)v->aw * v->bps;
    put_plane(v->upCpu, row, y, ystride, (size_t)c->w * v->bps, c->h, v->ah, v->bps);
    put_plane(v->upCpu + row * v->ah, row, uv, uvstride, (size_t)c->w * v->bps, c->h / 2, v->ah / 2, 2 * v->bps);

    // upload
    VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    VKCHK(v->vkBeginCommandBuffer(v->cbXfer, &cbi));
    v->layout[SRC] = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier(v, v->cbXfer, SRC, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy cp[2] = {
        { 0, v->aw, v->ah, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { v->aw, v->ah, 1 } },
        { row * v->ah, v->aw / 2, v->ah / 2, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { v->aw / 2, v->ah / 2, 1 } } };
    v->vkCmdCopyBufferToImage(v->cbXfer, v->up, v->img[SRC], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, cp);
    barrier(v, v->cbXfer, SRC, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
    VKCHK(v->vkEndCommandBuffer(v->cbXfer));
    VkSubmitInfo sx = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &v->cbXfer, 1, &v->sem };
    VKCHK(v->vkQueueSubmit(v->qXfer, 1, &sx, VK_NULL_HANDLE));

    // the picture and its reference
    const int cur = v->cur, ref = cur ^ 1;
    const VkExtent2D ext = { v->cw, v->ch };
    VkVideoPictureResourceInfoKHR res[NIMG];
    for (int i = 0; i < NIMG; i++) res[i] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, ext, 0, v->view[i] };
    const uint32_t n = v->sinceIdr;
    StdVideoEncodeH264ReferenceInfo i4[2] = { { 0 } }; VkVideoEncodeH264DpbSlotInfoKHR s4[2];
    StdVideoEncodeH265ReferenceInfo i5[2] = { { { 0 } } }; VkVideoEncodeH265DpbSlotInfoKHR s5[2];
    VkVideoReferenceSlotInfoKHR slot[2];   // [0] the reference, [1] this picture
    for (int k = 0; k < 2; k++) {
        const uint32_t num = k ? n : n - 1; const int s = k ? cur : ref; const bool intra = k ? idr : n == 1;
        i4[k].primary_pic_type = intra ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P; i4[k].FrameNum = num; i4[k].PicOrderCnt = (int32_t)num * 2;
        i5[k].pic_type = intra ? STD_VIDEO_H265_PICTURE_TYPE_IDR : STD_VIDEO_H265_PICTURE_TYPE_P; i5[k].PicOrderCntVal = (int32_t)num;
        s4[k] = (VkVideoEncodeH264DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_DPB_SLOT_INFO_KHR, NULL, &i4[k] };
        s5[k] = (VkVideoEncodeH265DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_DPB_SLOT_INFO_KHR, NULL, &i5[k] };
        slot[k] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, c->codec == XEENC_H264 ? (void *)&s4[k] : (void *)&s5[k], s, &res[s] };
    }
    const int qp = c->rc == XEENC_CQP ? c->qp : 0;
    VkVideoEncodeInfoKHR ei = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_INFO_KHR, NULL, 0, v->bs, 0, v->bsSize, res[SRC], &slot[1], idr ? 0u : 1u, slot, 0 };
    // H.264
    StdVideoEncodeH264ReferenceListsInfo l4 = { { 0 } }; memset(l4.RefPicList0, 0xff, sizeof l4.RefPicList0); memset(l4.RefPicList1, 0xff, sizeof l4.RefPicList1);
    if (!idr) l4.RefPicList0[0] = (uint8_t)ref;
    StdVideoEncodeH264SliceHeader h4 = { { 0 } }; h4.slice_type = idr ? STD_VIDEO_H264_SLICE_TYPE_I : STD_VIDEO_H264_SLICE_TYPE_P;
    VkVideoEncodeH264NaluSliceInfoKHR n4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_NALU_SLICE_INFO_KHR, NULL, qp, &h4 };
    StdVideoEncodeH264PictureInfo pi4 = { { 0 } };
    pi4.flags.IdrPicFlag = idr; pi4.flags.is_reference = 1; pi4.idr_pic_id = (uint16_t)v->idrId;
    pi4.primary_pic_type = idr ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P;
    pi4.frame_num = n & 0xff; pi4.PicOrderCnt = (int32_t)n * 2; pi4.pRefLists = &l4;
    VkVideoEncodeH264PictureInfoKHR e4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PICTURE_INFO_KHR, NULL, 1, &n4, &pi4, VK_FALSE };
    // HEVC
    StdVideoEncodeH265ReferenceListsInfo l5 = { { 0 } }; memset(l5.RefPicList0, 0xff, sizeof l5.RefPicList0); memset(l5.RefPicList1, 0xff, sizeof l5.RefPicList1);
    if (!idr) l5.RefPicList0[0] = (uint8_t)ref;
    StdVideoEncodeH265SliceSegmentHeader h5 = { { 0 } };
    h5.flags.first_slice_segment_in_pic_flag = 1; h5.flags.slice_sao_luma_flag = h5.flags.slice_sao_chroma_flag = 1; h5.flags.slice_loop_filter_across_slices_enabled_flag = 1;
    h5.slice_type = idr ? STD_VIDEO_H265_SLICE_TYPE_I : STD_VIDEO_H265_SLICE_TYPE_P; h5.MaxNumMergeCand = 5;
    VkVideoEncodeH265NaluSliceSegmentInfoKHR n5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_NALU_SLICE_SEGMENT_INFO_KHR, NULL, qp, &h5 };
    StdVideoEncodeH265PictureInfo pi5 = { { 0 } };
    pi5.flags.is_reference = 1; pi5.flags.IrapPicFlag = idr; pi5.flags.pic_output_flag = 1; pi5.flags.short_term_ref_pic_set_sps_flag = 1;
    pi5.pic_type = idr ? STD_VIDEO_H265_PICTURE_TYPE_IDR : STD_VIDEO_H265_PICTURE_TYPE_P; pi5.PicOrderCntVal = (int32_t)n; pi5.pRefLists = &l5;
    VkVideoEncodeH265PictureInfoKHR e5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_PICTURE_INFO_KHR, NULL, 1, &n5, &pi5 };
    ei.pNext = c->codec == XEENC_H264 ? (void *)&e4 : (void *)&e5;

    VkCommandBuffer cb = v->cbEnc;
    VKCHK(v->vkBeginCommandBuffer(cb, &cbi));
    v->vkCmdResetQueryPool(cb, v->query, 0, 1);
    v->layout[cur] = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier(v, cb, cur, VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_WRITE_BIT_KHR);
    barrier(v, cb, SRC, VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR, VK_ACCESS_2_VIDEO_ENCODE_READ_BIT_KHR);
    VkVideoReferenceSlotInfoKHR bs[2] = { slot[0], slot[1] }; bs[1].slotIndex = -1;   // -1: activated by this picture
    Rate rate; rate_fill(v, &rate);
    VkVideoBeginCodingInfoKHR bci = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, v->started && !v->rateChanged ? &rate.rc : NULL, 0, v->session, v->params, idr ? 1u : 2u, idr ? &bs[1] : bs };
    v->vkCmdBeginVideoCodingKHR(cb, &bci);
    if (!v->started || v->rateChanged) {
        VkVideoCodingControlInfoKHR cc = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, &rate.rc,
            VK_VIDEO_CODING_CONTROL_ENCODE_RATE_CONTROL_BIT_KHR | (v->started ? 0 : VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR) };
        v->vkCmdControlVideoCodingKHR(cb, &cc);
    }
    v->vkCmdBeginQuery(cb, v->query, 0, 0);
    v->vkCmdEncodeVideoKHR(cb, &ei);
    v->vkCmdEndQuery(cb, v->query, 0);
    VkVideoEndCodingInfoKHR eci = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    v->vkCmdEndVideoCodingKHR(cb, &eci);
    VKCHK(v->vkEndCommandBuffer(cb));
    const VkPipelineStageFlags ws = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo se = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &v->sem, &ws, 1, &cb, 0, NULL };
    VKCHK(v->vkResetFences(v->dev, 1, &v->fence));
    VKCHK(v->vkQueueSubmit(v->qEnc, 1, &se, v->fence));
    VKCHK(v->vkWaitForFences(v->dev, 1, &v->fence, VK_TRUE, 2000000000ull));
    struct { uint32_t off, bytes; int32_t status; } q = { 0 };
    VKCHK(v->vkGetQueryPoolResults(v->dev, v->query, 0, 1, sizeof q, &q, sizeof q, VK_QUERY_RESULT_WITH_STATUS_BIT_KHR));
    if (q.status <= 0 || !q.bytes || q.off + (VkDeviceSize)q.bytes > v->bsSize) { XERR("encode status %d, %u bytes", q.status, q.bytes); return -1; }
    *out = v->bsCpu + q.off; *len = q.bytes;
    if (isIdr) *isIdr = idr;
    if (ms) *ms = now_ms() - t0;
    v->started = true; v->rateChanged = false; v->sinceIdr++; v->cur = ref;
    return 0;
}
