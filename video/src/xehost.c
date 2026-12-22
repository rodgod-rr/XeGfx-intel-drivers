#include "xehost.h"
#include <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

_Thread_local const void *xehost_surface;
_Atomic unsigned xehost_copies;

bool xehost_wanted(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd)
{
    const char *e = getenv("XEVIDEO_DIRECT");
    if (e ? e[0] != '1' : access("/Library/GPUBundles/nvmtl-xe/video-direct", F_OK)) return false;
    PFN_vkEnumerateDeviceExtensionProperties en = (PFN_vkEnumerateDeviceExtensionProperties)gipa(inst, "vkEnumerateDeviceExtensionProperties");
    uint32_t n = 0; bool ok = false;
    if (!en || en(pd, NULL, &n, NULL) != VK_SUCCESS || !n) return false;
    VkExtensionProperties *p = calloc(n, sizeof *p);
    if (p && en(pd, NULL, &n, p) >= 0) for (uint32_t i = 0; i < n; i++) if (!strcmp(p[i].extensionName, "VK_EXT_external_memory_host")) ok = true;
    free(p);
    return ok;
}

void xehost_open(XeHost *h, PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd, VkDevice dev)
{
    memset(h, 0, sizeof *h); h->dev = dev;
    PFN_vkGetDeviceProcAddr g = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
    PFN_vkGetPhysicalDeviceProperties2 pp = (PFN_vkGetPhysicalDeviceProperties2)gipa(inst, "vkGetPhysicalDeviceProperties2");
    PFN_vkGetPhysicalDeviceMemoryProperties mp = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
    if (!g || !pp || !mp) return;
#define F(f) h->f = (PFN_vk##f)g(dev, "vk" #f)
    F(CreateBuffer); F(DestroyBuffer); F(AllocateMemory); F(FreeMemory); F(BindBufferMemory); F(GetBufferMemoryRequirements);
#undef F
    h->HostProps = (PFN_vkGetMemoryHostPointerPropertiesEXT)g(dev, "vkGetMemoryHostPointerPropertiesEXT");
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hp }; pp(pd, &p2);
    VkPhysicalDeviceMemoryProperties m; mp(pd, &m);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((m.memoryTypes[i].propertyFlags & want) == want) h->hostTypes |= 1u << i;
    h->align = hp.minImportedHostPointerAlignment;
    h->on = h->CreateBuffer && h->DestroyBuffer && h->AllocateMemory && h->FreeMemory && h->BindBufferMemory && h->GetBufferMemoryRequirements &&
            h->HostProps && h->hostTypes && h->align && !(h->align & (h->align - 1)) && h->align <= 65536;
}

static void drop(XeHost *h, int i)
{
    if (h->e[i].buf) h->DestroyBuffer(h->dev, h->e[i].buf, NULL);
    if (h->e[i].mem) h->FreeMemory(h->dev, h->e[i].mem, NULL);
    if (h->e[i].surf) CFRelease(h->e[i].surf);
    memset(&h->e[i], 0, sizeof h->e[i]);
}
void xehost_close(XeHost *h) { if (h->dev) for (int i = 0; i < XEHOST_MAX; i++) drop(h, i); memset(h, 0, sizeof *h); }

static VkBuffer import(XeHost *h, uint8_t *base, size_t size)
{
    int s = 0;   // a surface already mapped, else the least recently used place. Every copy is waited for, so none is in use
    for (int i = 0; i < XEHOST_MAX; i++) {
        if (h->e[i].surf == xehost_surface && h->e[i].base == base && h->e[i].size == size) { h->e[i].used = ++h->tick; return h->e[i].buf; }
        if (h->e[i].used < h->e[s].used) s = i;
    }
    drop(h, s);
    VkMemoryHostPointerPropertiesEXT hp = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
    const VkExternalMemoryHandleTypeFlagBits ht = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    if (h->HostProps(h->dev, ht, base, &hp) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkExternalMemoryBufferCreateInfo eb = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, ht };
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &eb, 0, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    if (h->CreateBuffer(h->dev, &bi, NULL, &h->e[s].buf) != VK_SUCCESS) { h->e[s].buf = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    VkMemoryRequirements r; h->GetBufferMemoryRequirements(h->dev, h->e[s].buf, &r);
    const uint32_t t = r.memoryTypeBits & hp.memoryTypeBits & h->hostTypes;
    VkImportMemoryHostPointerInfoEXT ip = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, NULL, ht, base };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ip, size, t ? (uint32_t)__builtin_ctz(t) : 0 };
    if (!t || r.size > size || h->AllocateMemory(h->dev, &ai, NULL, &h->e[s].mem) != VK_SUCCESS) { h->e[s].mem = VK_NULL_HANDLE; drop(h, s); return VK_NULL_HANDLE; }
    if (h->BindBufferMemory(h->dev, h->e[s].buf, h->e[s].mem, 0) != VK_SUCCESS) { drop(h, s); return VK_NULL_HANDLE; }
    h->e[s].surf = CFRetain(xehost_surface); h->e[s].base = base; h->e[s].size = size; h->e[s].used = ++h->tick;
    return h->e[s].buf;
}

VkBuffer xehost_target(XeHost *h, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned x0, unsigned y0,
                       unsigned w, unsigned hgt, unsigned bps, VkBufferImageCopy c[2])
{
    if (!h->on || !xehost_surface) return VK_NULL_HANDLE;
    const unsigned cw = (w + 1) / 2, ch = (hgt + 1) / 2;
    // the planes in order, inside one allocation, with strides that are whole texels
    if (!w || !hgt || uv < y + ystride * (hgt - 1) + (size_t)w * bps || (size_t)(uv - y) > ((size_t)1 << 28) || ystride % bps || uvstride % (2 * bps) ||
        ystride < (size_t)w * bps || uvstride < (size_t)cw * 2 * bps) return VK_NULL_HANDLE;
    uint8_t *base = (uint8_t *)((uintptr_t)y & ~(uintptr_t)(h->align - 1));
    const size_t end = (size_t)(uv - base) + uvstride * (ch - 1) + (size_t)cw * 2 * bps, size = (end + h->align - 1) & ~(size_t)(h->align - 1);
    if ((size_t)(y - base) % 4 || (size_t)(uv - base) % 4) return VK_NULL_HANDLE;
    VkBuffer b = import(h, base, size);
    if (!b) { if (++h->refused >= 8 && !h->direct) h->on = false; return VK_NULL_HANDLE; }
    h->direct++; xehost_copies++;
    c[0] = (VkBufferImageCopy){ (VkDeviceSize)(y - base), (uint32_t)(ystride / bps), 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 },
        { (int32_t)x0, (int32_t)y0, 0 }, { w, hgt, 1 } };
    c[1] = (VkBufferImageCopy){ (VkDeviceSize)(uv - base), (uint32_t)(uvstride / (2 * bps)), 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 },
        { (int32_t)(x0 / 2), (int32_t)(y0 / 2), 0 }, { cw, ch, 1 } };
    return b;
}
