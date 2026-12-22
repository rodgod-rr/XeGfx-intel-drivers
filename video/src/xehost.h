// xehost: a decoded picture copied by the GPU straight into the client's surface (VK_EXT_external_memory_host), instead of into a
// buffer the CPU then copies out of. Off by default: XEVIDEO_DIRECT=1, or the file /Library/GPUBundles/nvmtl-xe/video-direct.
// Any refusal returns no buffer and the decoder reads back as before.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

enum { XEHOST_MAX = 24 };
typedef struct {
    bool on; VkDevice dev; VkDeviceSize align; uint32_t hostTypes;
    PFN_vkCreateBuffer CreateBuffer; PFN_vkDestroyBuffer DestroyBuffer; PFN_vkAllocateMemory AllocateMemory; PFN_vkFreeMemory FreeMemory;
    PFN_vkBindBufferMemory BindBufferMemory; PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkGetMemoryHostPointerPropertiesEXT HostProps;
    struct { const void *surf; uint8_t *base; size_t size; VkBuffer buf; VkDeviceMemory mem; uint64_t used; } e[XEHOST_MAX];
    uint64_t tick; unsigned direct, refused;
} XeHost;

// The IOSurface behind the planes of the next read on this thread (set by the caller, NULL: read back). The import keeps a
// reference on it, so its pages stay the same ones while the GPU maps them.
extern _Thread_local const void *xehost_surface;
extern _Atomic unsigned xehost_copies;   // pictures copied this way in the process

bool xehost_wanted(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd);   // before vkCreateDevice: enable the extension
void xehost_open(XeHost *h, PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd, VkDevice dev);
void xehost_close(XeHost *h);   // the device must be idle
// The buffer over both planes and the two regions for a w x h picture at (x0, y0); bps: bytes per sample. VK_NULL_HANDLE: read back.
VkBuffer xehost_target(XeHost *h, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned x0, unsigned y0,
                       unsigned w, unsigned hgt, unsigned bps, VkBufferImageCopy c[2]);
