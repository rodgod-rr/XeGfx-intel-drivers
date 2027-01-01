/*
 * NullMoth NVIDIA driver for macOS
 * Copyright (c) 2026 NullMoth Systems.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */

#import <Metal/Metal.h>
#import "NVMTLObjects.h"
#import <IOSurface/IOSurfaceRef.h>
#include <mach/mach_vm.h>
#include <stdatomic.h>
#include <mach/vm_region.h>
@implementation NVMTLDevice (Contract)
- (NSUInteger)doubleFPConfig { return 0; }
- (NSUInteger)featureProfile { return 10002; }
- (NSUInteger)getTimestampFrequency { return 1000000000ULL; }
- (NSUInteger)halfFPConfig { return 0; }
- (BOOL)isDepth24Stencil8PixelFormatSupported { return YES; }
- (BOOL)metalAssertionsEnabled { return NO; }
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(NSUInteger)a0 { return 256; }
static void nvbt(const char *tag, int *count, int max);
- (id)newBufferWithBytesNoCopy:(void *)a0 length:(NSUInteger)a1 options:(NSUInteger)a2 deallocator:(id)a3
{
    const MTLStorageMode sm = (MTLStorageMode)((a2 >> MTLResourceStorageModeShift) & 0xF);
    if (!a1) { nvlog("newBufferWithBytesNoCopy: zero length -> nil (the deallocator is not called)"); return nil; }
    if (sm == MTLStorageModePrivate || sm == MTLStorageModeMemoryless) {
        nvlog("newBufferWithBytesNoCopy: storage mode %d -> nil (a real driver ABORTS: storageModePrivate incompatible with ...WithBytes variant of newBuffer)", (int)sm);
        return nil; }
    if (!a0) {
        NVMTLBuffer *z = (NVMTLBuffer *)[self newBufferWithLength:a1 options:a2];
        if (!z) { nvlog("newBufferWithBytesNoCopy: NULL pointer, %lu bytes: no buffer to stand in -> nil", (unsigned long)a1); return nil; }
        void *zc = [z contents];
        if (zc) { memset(zc, 0, a1); if (z->_shadow.map) [z didModifyRange:NSMakeRange(0, a1)]; }
        if (a3) { void (^user)(void *, NSUInteger) = [a3 copy]; const NSUInteger n = a1;
                  z->_hostDealloc = ^(void *p, NSUInteger l) { (void)p; (void)l; user(NULL, n); }; }
        { static int said; if (!said++) nvlog("newBufferWithBytesNoCopy: NULL pointer, %lu bytes -> a zero-filled buffer of our own; its deallocator gets (NULL, %lu)", (unsigned long)a1, (unsigned long)a1); }
        return z;
    }
    if (nvmtl_vk_tk_on()) {   // <wtl> the pages of a surface as a plain buffer: what the GPU writes there says nothing about the surface (xg_tilekeep.h)
        mach_vm_address_t at = (mach_vm_address_t)a0; mach_vm_size_t n = 0; natural_t depth = 99; vm_region_submap_info_data_64_t ri; mach_msg_type_number_t nri = VM_REGION_SUBMAP_INFO_COUNT_64;
        if (mach_vm_region_recurse(mach_task_self(), &at, &n, &depth, (vm_region_recurse_info_t)&ri, &nri) == KERN_SUCCESS && ri.user_tag == VM_MEMORY_IOSURFACE && at <= (mach_vm_address_t)a0) nvmtl_vk_tk_alien();
    }   // </wtl>
    NVMTLBuffer *b = [NVMTLBuffer new];
    b->_storage = sm;
    b->_ropt = a2 & ((MTLResourceOptions)0xF | ((MTLResourceOptions)0x3 << MTLResourceHazardTrackingModeShift));
    b->_hostDealloc = a3 ? [a3 copy] : nil;
    // Managed on a discrete GPU means the GPU works on its own copy, synchronized by didModifyRange (CPU -> GPU) and
    // synchronizeResource (GPU -> CPU). Apple's OpenCL wraps every cl_mem this way; importing the pages zero-copy put
    // every kernel access across PCIe instead (a 5600x4200 byte-image rotate: 6.6 s per dispatch, Geekbench 6 OpenCL
    // Horizon Detection hit the 60 s GPU watchdog). The caller's pages become the managed shadow, so contents is still
    // the caller's pointer, and the GPU side lives in VRAM.
    // This used to apply only from 1 MiB up, on the theory that a small buffer's transfer outweighs the win. It does
    // not: the transfer is one DMA of the dirty range per submission, while a kernel that reads a small buffer reads it
    // once per thread. Geekbench 7 OpenCL keeps exactly its hottest data in small cl_mem objects - Particle Physics'
    // whole state (4 buffers, 0.1 MB, 1000 dispatches per chain), Video Filter's colour LUT (read per pixel), the
    // network weights and biases in Blur / Face / Super Resolution, the path tracer's ray counters (atomics) - and
    // every one of those accesses crossed PCIe: those workloads ran at 0.4-12% of the same card under OpenCL on
    // Windows, while the two whose buffers are all large (Horizon, Fluid) ran at 64-82%.
    // NVMTL_MANAGED_VRAM_MIN=<bytes> sets the floor (1048576 restores the old behaviour).
    static NSUInteger vramMin = NSUIntegerMax;
    if (vramMin == NSUIntegerMax) {
        const char *e = getenv("NVMTL_MANAGED_VRAM_MIN");
        vramMin = e && *e ? (NSUInteger)strtoull(e, NULL, 0) : 0;
        nvlog("newBufferWithBytesNoCopy: managed buffers from %lu bytes get a VRAM copy (NVMTL_MANAGED_VRAM_MIN=%s)",
              (unsigned long)vramMin, e ? e : "unset");
    }
    const int oneCopy = nvmtl_managed_sysmem();   // <wtl> Intel: the pages below are imported and used as they are, as for Shared
    if (sm == MTLStorageModeManaged && !oneCopy && a1 >= vramMin && nvmtl_vk_buffer_import_host(a0, a1, &b->_shadow) == 0) {
        if (nvmtl_vk_buffer_create(a1, 0, &b->_b) == 0) {
            [b didModifyRange:NSMakeRange(0, a1)];
            { static int said; if (!said++) nvlog("newBufferWithBytesNoCopy: managed %lu bytes -> VRAM copy, caller's pages are the shadow", (unsigned long)a1); }
            return b;
        }
        nvlog("newBufferWithBytesNoCopy: managed %lu bytes: VRAM refused - the GPU reads the caller's pages directly", (unsigned long)a1);
        b->_b = b->_shadow; memset(&b->_shadow, 0, sizeof b->_shadow);
        return b;
    }
    // NVMTL_MANAGED_OWNED_VRAM=1: a Managed range the driver cannot import (an unaligned pointer or an unpadded length)
    // used to fall to the copy below, where the GPU reads a system-memory copy over PCIe. It now gets a VRAM working
    // copy like an importable one: owned staging memory carries the transfers and the caller's pages stay what contents
    // returns (nvmtl_shared_wc.h finds the changed pages at each submit).
    if (sm == MTLStorageModeManaged && !oneCopy && a1 >= vramMin) {
        static int owned = -1;
        if (owned < 0) { const char *e = getenv("NVMTL_MANAGED_OWNED_VRAM"); owned = e && e[0] == '1';
                         nvlog("newBufferWithBytesNoCopy: unimportable managed ranges %s (NVMTL_MANAGED_OWNED_VRAM=%s)", owned ? "get a VRAM copy with owned staging" : "use the system-memory copy", e ? e : "unset"); }
        if (owned) {
            nvmtl_swc *s = (nvmtl_swc *)calloc(1, sizeof *s);
            memset(&b->_shadow, 0, sizeof b->_shadow);
            if (s && nvmtl_swc_init(s, a1) == 0 && nvmtl_vk_buffer_create(a1, 1, &b->_shadow) == 0 && b->_shadow.map &&
                nvmtl_vk_buffer_create(a1, 0, &b->_b) == 0 && !b->_b.map) {
                b->_hostPtr = a0; b->_hostLen = (size_t)a1; b->_swc = s;
                { static int said; if (!said++) nvlog("newBufferWithBytesNoCopy: managed %lu bytes at %p cannot be imported -> VRAM copy with owned staging", (unsigned long)a1, a0); }
                return b;
            }
            if (s) { nvmtl_swc_free(s); free(s); }
            if (b->_shadow.buf) nvmtl_vk_buffer_destroy(&b->_shadow);
            memset(&b->_shadow, 0, sizeof b->_shadow);
            if (b->_b.buf) nvmtl_vk_buffer_destroy(&b->_b);
            memset(&b->_b, 0, sizeof b->_b);
            nvlog("newBufferWithBytesNoCopy: managed %lu bytes: VRAM copy refused - the system-memory copy", (unsigned long)a1);
        }
    }
    // <wtl> I-123: read-only anonymous pages (ImageIO's decoded wallpaper, LayerKit's client backing stores) are imported
    // too, as macOS does: XeGfx holds them for reading and gives the GPU read-only PTEs. The copy below (I-122) stays for
    // what the kext refuses (a mapped file) or an older kext.
    int ro = 0;
    if (nvmtl_vk_buffer_import_host_readable(a0, a1, &b->_b, &ro) == 0) {
        static int said; if (!said++) nvlog("newBufferWithBytesNoCopy: IMPORTED the caller's pages (%lu bytes at %p) \u2014 zero copy", (unsigned long)a1, a0);
        if (ro) {
            b->_hostRO = YES;   // no _hostPtr (nothing to resync), but the tiled/view stand-ins over these pages inherit it: no sync-out into them
            static _Atomic unsigned long long n, by; const unsigned long long k = atomic_fetch_add(&n, 1) + 1; atomic_fetch_add(&by, a1);
            if (!(k & (k - 1))) nvlog("newBufferWithBytesNoCopy: %llu read-only buffers IMPORTED zero-copy (%llu MB, last %lu bytes at %p)",
                                      k, atomic_load(&by) >> 20, (unsigned long)a1, a0);
        }
        return b;
    }
    // </wtl>
    if (nvmtl_vk_buffer_create(a1, 1, &b->_b) || !b->_b.map) {
        nvmtl_alloc_failed("newBufferWithBytesNoCopy");
        nvlog("newBufferWithBytesNoCopy: could neither import nor allocate %lu bytes -> nil", (unsigned long)a1);
        return nil;
    }
    memcpy(b->_b.map, a0, a1);
    // <wtl> I-122: WindowServer hands over pages it can only read (ImageIO's decoded wallpaper, 33 MB at 4K; LayerKit's
    // client backing stores), so the import above is refused and this copy is all the GPU sees. Resyncing it at every
    // submission (and holding the part back from submit-ahead for it) cost a 33 MB memcpy per composite. Pages that are
    // private to this process and can never be made writable again (max protection without write) cannot change: one
    // copy is the whole contract. Pages that are read-only here but shared can still be rewritten by their owner, so they
    // keep the per-submission resync, but nothing on this side ever writes them back.
    {
        mach_vm_address_t ra = (mach_vm_address_t)a0; mach_vm_size_t rs = 0; natural_t depth = 8;
        vm_region_submap_info_data_64_t ri; mach_msg_type_number_t cnt = VM_REGION_SUBMAP_INFO_COUNT_64;
        const kern_return_t kr = mach_vm_region_recurse(mach_task_self(), &ra, &rs, &depth, (vm_region_recurse_info_t)&ri, &cnt);
        const BOOL covers = kr == KERN_SUCCESS && ra <= (mach_vm_address_t)a0 && ra + rs >= (mach_vm_address_t)a0 + a1;
        const BOOL ro = covers && !(ri.protection & VM_PROT_WRITE);
        const BOOL frozen = ro && !(ri.max_protection & VM_PROT_WRITE) && ri.share_mode == SM_PRIVATE;
        static _Atomic unsigned long long nf, nr, nw, bf;
        if (frozen) {
            const unsigned long long k = atomic_fetch_add(&nf, 1) + 1; atomic_fetch_add(&bf, a1);
            if (!(k & (k - 1))) nvlog("newBufferWithBytesNoCopy: %llu read-only private buffers copied ONCE (%llu MB) - their pages can never change (last: %lu bytes, tag %u)",
                                      k, atomic_load(&bf) >> 20, (unsigned long)a1, ri.user_tag);
            return b;
        }
        b->_hostPtr = a0; b->_hostLen = (size_t)a1; b->_hostKind = 1; b->_hostRO = ro;
        const unsigned long long k = atomic_fetch_add(ro ? &nr : &nw, 1) + 1;
        if (!(k & (k - 1))) nvlog("newBufferWithBytesNoCopy: %llu %s buffers resynced at every submission (last: %lu bytes, tag %u share %u)",
                                  k, ro ? "read-only SHARED" : "writable", (unsigned long)a1, covers ? ri.user_tag : 0, covers ? ri.share_mode : 0);
    }
    { static int said; if (!said++) nvlog("newBufferWithBytesNoCopy: COPIED %lu bytes at %p (import alignment %zu) \u2014 resynced at every submission",
                                          (unsigned long)a1, a0, nvmtl_vk_host_import_align()); }
    return b;
}
- (id)newBufferWithDescriptor:(id)a0 { nvlog("newBufferWithDescriptor: -> nil (not built yet)"); return nil; }
- (id)newBufferWithIOSurface:(IOSurfaceRef)a0 { nvlog("newBufferWithIOSurface: -> nil (not built yet)"); return nil; }
- (id)newIndirectCommandBufferWithDescriptor:(id)a0 maxCount:(NSUInteger)a1 options:(NSUInteger)a2 { nvlog("newIndirectCommandBufferWithDescriptor:maxCount:options: -> nil (not built yet)"); return nil; }
- (id)newIndirectComputeCommandEncoderWithBuffer:(id)a0 { nvlog("newIndirectComputeCommandEncoderWithBuffer: -> nil (not built yet)"); return nil; }
- (id)newIndirectRenderCommandEncoderWithBuffer:(id)a0 { nvlog("newIndirectRenderCommandEncoderWithBuffer: -> nil (not built yet)"); return nil; }
- (id)newMotionEstimationPipelineWithDescriptor:(id)a0 { nvlog("newMotionEstimationPipelineWithDescriptor: -> nil (not built yet)"); return nil; }
- (id)newVisibleFunctionTableWithDescriptor:(id)a0 { nvlog("newVisibleFunctionTableWithDescriptor: -> nil (not built yet)"); return nil; }
- (void)receive:(id)a0 { nvlog("receive: (ignored)"); }
- (void)reserveResourceIndicesForResourceType:(NSUInteger)a0 indices:(NSUInteger *)a1 indexCount:(NSUInteger)a2 { nvlog("reserveResourceIndicesForResourceType:indices:indexCount: (ignored)"); }
- (NSUInteger)resourcePatchingTypeForResourceType:(NSUInteger)a0 { return 0; }
- (void)setMetalAssertionsEnabled:(BOOL)a0 { nvlog("setMetalAssertionsEnabled: (ignored)"); }
- (NSUInteger)singleFPConfig { return 0; }
// Sparse tile sizes are the device's own sparse block shapes (nvmtl_sparse_query.h); a format the device reports none for has size (0, 0, 0).
static MTLSize nvmtl_sparse_size(NSUInteger type, NSUInteger pixelFormat, NSUInteger samples) {
    uint32_t vk = 0, bpp = 0, g[3] = { 0, 0, 0 }; int a8 = 0;
    if (nvmtl_pixfmt((MTLPixelFormat)pixelFormat, &vk, &bpp, &a8) || a8 || nvmtl_vk_sparse_granularity(vk, type == MTLTextureType3D, (uint32_t)samples, g)) return MTLSizeMake(0, 0, 0);
    return MTLSizeMake(g[0], g[1], g[2]);
}
- (MTLSize)sparseTileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 { return nvmtl_sparse_size(a0, a1, a2); }
- (MTLSize)sparseTileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 sparsePageSize:(NSInteger)a3 { return nvmtl_sparse_size(a0, a1, a2); }
- (MTLSize)tileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 { return nvmtl_sparse_size(a0, a1, a2); }
- (NSUInteger)sparseTileSizeInBytes { uint32_t g[3]; return (NSUInteger)nvmtl_sparse_tile_bytes(nvmtl_vk_sparse_granularity(VK_FORMAT_R8G8B8A8_UNORM, 0, 1, g) == 0); }
- (NSUInteger)sparseTileSizeInBytesForSparsePageSize:(NSInteger)pageSize { return [self sparseTileSizeInBytes]; }
@end
