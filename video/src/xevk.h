// xevk: the Vulkan Video side shared by the HEVC and AV1 decoders (xehevcdec.c, xeav1dec.c): the device with its video
// decode queue, one video session, the pictures (each surface is one DPB slot and the decode output: ANV's decode
// output and DPB coincide), the bitstream buffer, one decode per submission and the read back to host memory.
// The H.264 and VP9 decoders keep their own copies of this (written first, tested as they are).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "xehost.h"

enum { XEVK_MAX_SURFACES = 18 };

#define XEVK_FUNCS(X) \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceVideoCapabilitiesKHR) X(vkGetPhysicalDeviceVideoFormatPropertiesKHR) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr) X(vkDestroyInstance)
#define XEVK_DFUNCS(X) \
    X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkQueueSubmit) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateBuffer) \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) \
    X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) X(vkCreateVideoSessionKHR) \
    X(vkGetVideoSessionMemoryRequirementsKHR) X(vkBindVideoSessionMemoryKHR) X(vkCreateVideoSessionParametersKHR) \
    X(vkDestroyVideoSessionParametersKHR) X(vkCmdBeginVideoCodingKHR) X(vkCmdEndVideoCodingKHR) \
    X(vkCmdControlVideoCodingKHR) X(vkCmdDecodeVideoKHR) X(vkCmdPipelineBarrier2) X(vkCmdCopyImageToBuffer) \
    X(vkDeviceWaitIdle) X(vkDestroyDevice) X(vkDestroyVideoSessionKHR)

typedef struct {
    void *lib;
    PFN_vkGetInstanceProcAddr gipa;
#define X(f) PFN_##f f;
    XEVK_FUNCS(X) XEVK_DFUNCS(X)
#undef X
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev;
    uint32_t qfDec, qfXfer; VkQueue qDec, qXfer;
    VkCommandPool poolDec, poolXfer; VkCommandBuffer cbDec, cbXfer; VkFence fence;
    VkVideoProfileInfoKHR prof; VkVideoProfileListInfoKHR profList;
    VkVideoSessionKHR session; VkVideoSessionParametersKHR params; bool reset_done;
    VkExtensionProperties stdHeader;
    VkFormat fmt; VkExtent2D maxExt; unsigned bps;   // bytes per sample: 1 (NV12) or 2 (P010)
    int nsurf;
    VkDeviceSize bsAlign, bsSizeAlign, bsRange;
    VkDeviceMemory mem[96]; int nmem;   // every allocation, freed at close
    VkBuffer bs; VkDeviceMemory bsMem; uint8_t *bsCpu; VkDeviceSize bsSize;
    VkImage img[XEVK_MAX_SURFACES]; VkImageView view[XEVK_MAX_SURFACES]; VkImageLayout layout[XEVK_MAX_SURFACES];
    VkExtent2D coded[XEVK_MAX_SURFACES];
    VkBuffer rd; VkDeviceMemory rdMem; uint8_t *rdCpu; VkDeviceSize rdSize;
    XeHost host;   // copies straight into the client's surface
} XeVkVid;

typedef struct {
    const char *name;                        // for the instance and the log
    VkVideoCodecOperationFlagBitsKHR op;
    const void *codecProfile;                // VkVideoDecode*ProfileInfoKHR
    void *codecCaps;                         // VkVideoDecode*CapabilitiesKHR, filled in
    const char *ext;                         // VK_KHR_video_decode_*
    void *features;                          // pNext chain for vkCreateDevice (may be NULL)
    int bitDepth;                            // 8 or 10
    unsigned maxW, maxH;                     // the largest coded size of the session
    int nsurf, maxRefs;
} XeVkCfg;

extern void (*xevk_log)(const char *msg);    // where errors go (NULL: stderr)
int  xevk_open(XeVkVid *v, const XeVkCfg *c);
void xevk_close(XeVkVid *v);
// Copies one picture's bitstream into the bitstream buffer (padded to the device's alignment). 0 or -1.
int  xevk_bitstream(XeVkVid *v, const uint8_t *data, size_t len);
VkVideoPictureResourceInfoKHR xevk_res(XeVkVid *v, int surf, VkExtent2D coded);
// Decodes into di->pSetupReferenceSlot's surface (its slotIndex): fills in the bitstream fields, begins coding with the
// references and the setup slot (activated by this decode), waits. *ms: submit to done. 0 or -1.
int  xevk_decode(XeVkVid *v, VkVideoDecodeInfoKHR *di, double *ms);
// The w x h picture at (x0, y0) of a surface: NV12, or P010 for 10-bit (value in the top 10 bits). x0, y0 even.
int  xevk_read(XeVkVid *v, int surf, unsigned x0, unsigned y0, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride,
               unsigned w, unsigned h);
