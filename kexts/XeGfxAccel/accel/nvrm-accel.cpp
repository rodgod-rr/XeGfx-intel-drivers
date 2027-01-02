/*
 * NullMoth NVIDIA driver for macOS
 * Copyright (c) 2026 NullMoth Systems.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */

#include "../nvrm_off.h"
#ifdef NMX_ACCEL
// NMXAccel: this accelerator built for the AMD and Intel GPUs that NMXGPU drives (see nmx_accel_names.h)
#include "nmx_accel_names.h"
#endif
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <IOKit/pci/IOPCIDevice.h>
#ifdef NMX_XEGFX
#include <IOKit/graphics/IOFramebuffer.h>   // the boot framebuffer's aperture and mode
#include "../../XeGfxIntelFB/xefb_hdmi_consumer.h"
#include "../../XeGfxIntelFB/xefb_hdmi_bootbind.h"
#include "../../XeGfxIntelFB/xefb_hdmi_pipeboot.h"
#include "../../XeGfxIntelFB/xefb_hdmi_drain.h"
#endif
#include <pexpert/pexpert.h>
#include <libkern/OSKextLib.h>
#include <mach/kmod.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IORangeAllocator.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOMemoryDescriptor.h>
#include "IOAccelerator.h"
#include "IOGraphicsAccelerator2.h"
#include "IOAccelEventMachineFast2.h"
#include "IOAccelLegacyDisplayMachine.h"
#include "IOAccelTask.h"
#include "IOAccelMemoryMap.h"
#include "../nvrm_gpuva_abi.h"
class NVMemoryMap;
static unsigned long long nvAccelGpuVaAlloc(IOAccelMemoryMap *map,
                                           unsigned long long len, unsigned long long align);
static void               nvAccelGpuVaFree(IOAccelMemoryMap *map);
static bool               nvAccelFlipTo(IOAccelResource2 *res);
static bool               nvAccelCopyToScanout(IOAccelResource2 *res);
void                      nvAccelSwapProbe(IOAccelResource2 *a1, IOAccelResource2 *a2);
bool                      nvAccelResHasContent(IOAccelResource2 *res);
static void               nvAccelWriteStamp(int index, unsigned int value);
#ifdef NMX_ACCEL
#define NV_LOG_TAG "NMXAccel: "
#else
#define NV_LOG_TAG "NVAccel: "
#endif
#define ALOG(fmt, ...) do { kprintf(NV_LOG_TAG fmt "\n", ##__VA_ARGS__); IOLog(NV_LOG_TAG fmt "\n", ##__VA_ARGS__); } while (0)
// Per-allocation lines: WindowServer and every Metal app create resources continuously, and logging each one filled the
// system log (#242). They print only with the -nvaccelverbose boot-arg.
static bool xeaccel_verbose() { static int v = -1; if (v < 0) { int x = 0; v = PE_parse_boot_argn("-nvaccelverbose", &x, sizeof x) ? 1 : 0; } return v == 1; }
#define ALOGV(fmt, ...) do { if (xeaccel_verbose()) ALOG(fmt, ##__VA_ARGS__); } while (0)
#include <libkern/c++/OSSymbol.h>
#include "nvrm_vram_abi.h"
#include <IOKit/IODeviceMemory.h>
#include "tahoe_fwd.h"   // macOS 26: inherited slots Apple no longer exports, forwarded through its vtables
#include "nvaccel_stubs.h"
#include "nvkms-kapi.h"
#include <sys/sysctl.h>
#include <libkern/OSAtomic.h>

// ---- GPU core temperature, published into PerformanceStatistics -------------
// Same register the out-of-tree NvidiaSensor.kext reads. nouveau's gp100_temp_get() reads
// 0x020460 as well, but it insists on the "valid" bit (0x20000000) being set and returns
// -ENODEV otherwise; a GPU whose firmware is GSP-RM never sets it, which is why
// gp100_therm_new() refuses to attach at all under GSP. Here the range is the judge instead:
// a value outside 1..125 C is treated as "no reading" rather than published.
static constexpr UInt32   kNvTsensOffset     = 0x20460;
static constexpr UInt32   kNvTsensValueMask  = 0x0001fff8u;
static constexpr unsigned kNvTempMinC        = 1;
static constexpr unsigned kNvTempMaxC        = 125;
// The family rewrites PerformanceStatistics 0.25-2 s apart, so a slower writer would be
// overwritten before iStat reads it; 250 ms keeps our key present essentially always.
static constexpr unsigned kNvTempIntervalMs  = 250;
// Nothing touches BAR0 until the GPU has settled: bring-up still runs for a while after start().
static constexpr unsigned kNvTempFirstMs     = 5000;

extern "C" {   // kern/thread_call.h and kern/clock.h clash with the family headers here, so the KPIs are declared by hand
struct thread_call *thread_call_allocate(void (*func)(void *, void *), void *param0);
int thread_call_enter_delayed(struct thread_call *call, uint64_t deadline);
void clock_interval_to_deadline(uint32_t interval, uint32_t scale_factor, uint64_t *result);
uint64_t mach_absolute_time(void);
void absolutetime_to_nanoseconds(uint64_t abstime, uint64_t *result);
void proc_selfname(char *buf, int size);
}
static volatile SInt64 gCntVmAlloc, gCntVmAllocBytes, gCntVmDealloc, gCntVmDeallocBytes, gCntVmRefused,
                       gCntResNew, gCntResFree, gCntMapCommit, gCntMapRelease, gCntMapFree;
static void nvaccelInstallSysctl(void);
#ifdef NMX_XEGFX
extern SInt64 gCntPipeInit;
static SInt64 gHdmiR2Init,gHdmiR2Validate,gHdmiR2Submit,gHdmiR2Perform,gHdmiOfflineDrops;
static void nvXeTraceStart(void);
#endif
static int gNvAccelArmed = 0;
// 1 once the headless check restored the plugin name without arming (no NVIDIA display head). The Metal plugin reads it:
// a headless GPU hands frames to another GPU's WindowServer through system memory, so IOSurfaces must be copied out.
static int gNvHeadless = 0;
#ifdef NMX_XEGFX
// Dual-GPU mode (an Intel iGPU next to another GPU and its driver, e.g. NullMoth's NVIDIA one): the Metal plugin reports
// the Intel device as lowPower, so apps and frameworks that want the discrete GPU pick the other one and the Intel GPU
// stays the default and the compositor. -1 = automatic (on when another IOAccelerator exists), 0 = off, 1 = on.
// Boot-arg xegfxdual=0|1, or sysctl -w debug.xeaccel_dual (root; processes started after the change see it).
static int gXeDual = -1;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_dual, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeDual, 0,
           "dual-GPU mode: -1 automatic, 0 off, 1 on (the Intel Metal device reports lowPower)");
#endif
#ifdef NMX_ACCEL
SYSCTL_INT(_debug, OID_AUTO, nmxaccel_headless, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gNvHeadless, 0,
           "1 = AMD/Intel Metal device for apps; frames are copied to the framebuffer WindowServer draws");
#else
SYSCTL_INT(_debug, OID_AUTO, xeaccel_headless, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gNvHeadless, 0,
           "1 = no NVIDIA display: Metal device for apps only, WindowServer on the GPU that owns the display");
#endif
// 4 NVIDIA heads (nvfbheads=4) + 1 for an Intel built-in panel (NMIntelFB, IOFBDependentIndex 4): WindowServer composites
// that panel on the NVIDIA card and the display-pipe copy path below writes each frame into the Intel scan-out surface.
static const unsigned kNvMaxFB = 5;
static unsigned gNvHeadsPublished = 0, gNvHeadsRegistered = 0;
static unsigned gNvHeadsPiped = 0;
// The Intel built-in panel (head 4) joins only when this is 1. Off by default while the path is proven: a write at run
// time (then debug.xeaccelfb=3 and a WindowServer restart) can be undone by a reboot, so a hang never needs hands
// (the first virtual-panel test froze the machine at boot and needed a power cycle).
#ifdef NMX_XEGFX
static int gNvIgpu = 1;   // over XeGfx the Intel panel (NMIntelFB, head 4) is the only display this GPU has
#else
static int gNvIgpu = 0;
#endif
SYSCTL_INT(_debug, OID_AUTO, xeaccel_igpu, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gNvIgpu, 0,
           "1 = give an Intel built-in panel (NMIntelFB, head 4) a display pipe on this accelerator");

extern "C" kern_return_t _start(kmod_info_t *ki, void *d); extern "C" kern_return_t _stop(kmod_info_t *ki, void *d);
#if defined(NMX_ACCEL) && defined(NMX_XEGFX)
// the same accelerator over XeGfx (Intel Xe, branch xe): its own bundle id, matched only after XeGfx claims the GPU
extern "C" { KMOD_EXPLICIT_DECL(org.watchthelight.XeGfxAccel, "0.9", _start, _stop) }
#elif defined(NMX_ACCEL)
extern "C" { KMOD_EXPLICIT_DECL(com.nullmoth.NMXAccel, "0.1", _start, _stop) }
#else
extern "C" { KMOD_EXPLICIT_DECL(com.nullmoth.NVAccel, "0.1", _start, _stop) }
#endif
extern "C" kern_return_t _start(kmod_info_t *ki, void *d) { return KERN_SUCCESS; }
extern "C" kern_return_t _stop(kmod_info_t *ki, void *d)  { return KERN_SUCCESS; }

class NVEventMachine : public IOAccelEventMachineFast2 {
    OSDeclareDefaultStructors(NVEventMachine)
    NM_TAHOE_FWD(NVEventMachine)
public:
    void writeStamp(int s, vendevtCommandRec *r, unsigned int v) APPLE_KEXT_OVERRIDE {
        (void)r;
        nvAccelWriteStamp(s, v);
    }
    void prepareBarrier(vendevtBarrierRec *b) APPLE_KEXT_OVERRIDE { ALOG("EM prepareBarrier(%p)", b); }
    void completeBarrier(vendevtBarrierRec *b) APPLE_KEXT_OVERRIDE { ALOG("EM completeBarrier(%p)", b); }
    void writeBarrierElement(vendevtBarrierRec *b, int i, unsigned int v) APPLE_KEXT_OVERRIDE { ALOG("EM writeBarrierElement(%p, %d, %u)", b, i, v); }
    bool checkGPUProgress() APPLE_KEXT_OVERRIDE { return true; }
    bool checkChannelProgress(int ch) APPLE_KEXT_OVERRIDE { return true; }
    void *eventTimeout(int stamp) APPLE_KEXT_OVERRIDE { ALOG("EM eventTimeout(%d) — ignored, we do not use family channels", stamp); return nullptr; }
};
OSDefineMetaClassAndStructors(NVEventMachine, IOAccelEventMachineFast2)
static void (*gEnableAccel)(const char *why) = nullptr;
static int gNvScanout = 0;
static int gNvAperture = 0;
class NVDisplayMachine : public IOAccelLegacyDisplayMachine {
    OSDeclareDefaultStructors(NVDisplayMachine)
    NM_TAHOE_FWD(NVDisplayMachine)
public:
    bool displayModeWillChange() APPLE_KEXT_OVERRIDE { ALOG("DM displayModeWillChange"); return true; }
    bool displayModeDidChange() APPLE_KEXT_OVERRIDE {
        ALOG("DM displayModeDidChange -> true");
        if (gEnableAccel) gEnableAccel("displayModeDidChange");
        return true;
    }
};
OSDefineMetaClassAndStructors(NVDisplayMachine, IOAccelLegacyDisplayMachine)
#ifdef NMX_XEGFX
static volatile SInt64 gXeFakePhys = 0x400000000000ll;   // names of system-memory "VRAM", never real addresses
static IORangeAllocator *gXeVa;                          // GPU addresses the family wants; the Intel GPU never uses them
static IOLock *gXeVaLock;
#endif
#define NV_PRIVATE_VA_BASE  0x800000000000ull
#define NV_PRIVATE_VA_SIZE  0x000010000000ull
class NVTask : public IOAccelTask {
    OSDeclareDefaultStructors(NVTask)
    NM_TAHOE_FWD(NVTask)
public:
    IORangeAllocator *fVa = nullptr;
    unsigned fAllocLogged = 0, fPrivate = 0;
    unsigned long long allocate(const IOAccelMemoryMap *map) APPLE_KEXT_OVERRIDE {
        const unsigned long long len = map ? ((IOAccelMemoryMap *)map)->getLength() : 0;
        const unsigned long long align = map ? *(const volatile unsigned long long *)((const unsigned char *)map + 0x80) : 0;
        unsigned long long got = nvAccelGpuVaAlloc((IOAccelMemoryMap *)map, len, align);
        if (!got && fAllocLogged < 12)
            ALOG("NVTask::allocate: RM refused %llu bytes (align %llu) -- no GPU address", len, align);
        return got;
    }
    void deallocate(const IOAccelMemoryMap *map, unsigned long long addr) APPLE_KEXT_OVERRIDE {
        (void)addr;
        nvAccelGpuVaFree((IOAccelMemoryMap *)map);
    }
};
OSDefineMetaClassAndStructors(NVTask, IOAccelTask)
class NVMemoryMap : public IOAccelMemoryMap {
    OSDeclareDefaultStructors(NVMemoryMap)
    NM_TAHOE_FWD(NVMemoryMap)
public:
    IOAccelMemory     *fMem       = nullptr;
    unsigned int       fHVirt     = 0;
    unsigned int       fHRmMemory = 0;
    unsigned long long fGpuVa     = 0;
    unsigned long long fVaLen     = 0;
    bool               fMapped    = false;
    unsigned int fCommits = 0;
    bool init(IOGraphicsAccelerator2 *a, IOAccelTask *t, IOAccelMemory *m,
              unsigned int o) APPLE_KEXT_OVERRIDE {
        if (!IOAccelMemoryMap::init(a, t, m, o)) return false;
        fMem = m;
        if (fMem) fMem->retain();
        return true;
    }
    void free() APPLE_KEXT_OVERRIDE {
        if (fMem) { fMem->release(); fMem = nullptr; }
        IOAccelMemoryMap::free();
    }
    bool commitIntoGPUPageTable() APPLE_KEXT_OVERRIDE;
    void releaseFromGPUPageTable() APPLE_KEXT_OVERRIDE;
    bool updateGPUPageTable() APPLE_KEXT_OVERRIDE { return fMapped; }
};
OSDefineMetaClassAndStructors(NVMemoryMap, IOAccelMemoryMap)

#define NV_CARRIERS 32
class IOAccelNVRMCarrier : public IOService {
    OSDeclareDefaultStructors(IOAccelNVRMCarrier)
};
OSDefineMetaClassAndStructors(IOAccelNVRMCarrier, IOService)

#ifdef NMX_XEGFX
// WindowServer's sandbox lets it open /dev/dri read-only but never ioctl(2) a device node; it may open IOAccel*
// user clients. libdrm sends its ioctls here with the minor of its read-only fd, XeGfx checks the caller opened it.
static unsigned nvXeSurfMark(unsigned int id, bool pending);
static unsigned nvXePanelWait(unsigned int id);
static unsigned nvXeTileCtl(unsigned id, unsigned op);
extern "C" void *_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(void *root, unsigned int id, task_t task);
extern "C" void *_ZNK9IOSurface19getMemoryDescriptorEv(void *surface);
// I-120: WindowServer draws into display surfaces it holds only a read-only mapping of (the plugin's host import refuses
// them), so its GPU writes went to a private image that could never be copied back, and the panel copy read zeros:
// black frames whenever WindowServer presented one. NVIDIA gives such a surface VRAM in the kernel; here the kernel maps
// the surface's own pages writable into WindowServer a second time, and the plugin imports that mapping. Only
// WindowServer, only surfaces it can look up; the mappings live in its client and go when the client closes.
static IOService *gXeSurfRoot;
static IOLock *gXeMapLock;
static SInt64 gCntXeAlias, gCntXeAliasRefused, gCntXeAliasLive;
static bool nvXeIsWindowServer(void) { char nm[32] = { 0 }; proc_selfname(nm, sizeof nm); return !strcmp(nm, "WindowServer"); }
// App Sandbox apps (QuickTime, Safari, Preview) may not open /dev/dri at all, but system.sb lets them open any user
// client of an IOAccelerator, as NullMoth's NVK reaches NVIDIA's RM with no node either. Selector 5 opens a render
// node by name for them and selector 6 closes it; whatever the process leaves open closes with the client.
#define XG_DRM_MAX_OPEN 64
static IOService *nvXeResident(void) {
    static IOService *res;
    if (!res) { OSDictionary *m = IOService::serviceMatching("XeGfxResident"); if (m) { res = IOService::waitForMatchingService(m, 1000ULL * 1000 * 1000); m->release(); } }
    return res;
}
static int nvXeDrmCall(const char *fn, void *p1, void *p2) {
    IOService *res = nvXeResident();
    if (!res) return ENXIO;
    int err = EIO;
    const OSSymbol *s = OSSymbol::withCStringNoCopy(fn);
    IOReturn r = s ? res->callPlatformFunction(s, false, p1, p2, nullptr, &err) : kIOReturnNoMemory;
    if (s) s->release();
    return r == kIOReturnSuccess ? err : EIO;
}
static SInt64 gCntXeNodeless;
// <wtl> What the DRM user client's callers spend, per call kind: WindowServer (row 0) apart from every other process
// (row 1). Kinds 0-255 are the DRM ioctl numbers (cmd & 0xff, 0x40+ are the driver's own: 0x69 execbuffer2, 0x6c gem wait,
// 0x73 userptr...), 256+n the other selectors (257 surface mark, 258/259 alias, 260 panel wait, 261/262 node open/close).
// Wall time in the kernel, us; read and reset through debug.xeaccel_drm_calls (write 0).
#define XG_DRM_KINDS 263
static SInt64 gXeDrmN[2][XG_DRM_KINDS], gXeDrmUs[2][XG_DRM_KINDS];
static SInt64 gXeDrmT0;   // mach time of the last reset
static int xeaccel_drm_calls_sysctl SYSCTL_HANDLER_ARGS
{
    if (req->newptr) {
        int v = 1; int err = SYSCTL_IN(req, &v, sizeof v);
        if (err) return err;
        if (v != 0) return EINVAL;
        for (unsigned r = 0; r < 2; r++) for (unsigned k = 0; k < XG_DRM_KINDS; k++) { gXeDrmN[r][k] = 0; gXeDrmUs[r][k] = 0; }
        gXeDrmT0 = (SInt64)mach_absolute_time();
        return 0;
    }
    char *b = (char *)IOMallocZero(4096);
    if (!b) return ENOMEM;
    uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - (uint64_t)gXeDrmT0, &ns);
    int o = snprintf(b, 4096, "%llu ms since reset", (unsigned long long)(ns / 1000000));
    for (unsigned r = 0; r < 2; r++) {
        o += snprintf(b + o, 4096 - o, "\n%s:", r ? "others" : "WindowServer");
        bool used[XG_DRM_KINDS] = {};
        for (unsigned j = 0; j < 14 && o < 3900; j++) {   // the 14 that took the longest, longest first
            int best = -1;
            for (unsigned k = 0; k < XG_DRM_KINDS; k++)
                if (!used[k] && gXeDrmN[r][k] && (best < 0 || gXeDrmUs[r][k] > gXeDrmUs[r][best])) best = (int)k;
            if (best < 0) break;
            used[best] = true;
            if (best < 256) o += snprintf(b + o, 4096 - o, " ioctl 0x%02x n %lld us %lld |", best, (long long)gXeDrmN[r][best], (long long)gXeDrmUs[r][best]);
            else o += snprintf(b + o, 4096 - o, " sel %d n %lld us %lld |", best - 256, (long long)gXeDrmN[r][best], (long long)gXeDrmUs[r][best]);
        }
    }
    const int err = SYSCTL_OUT(req, b, strlen(b) + 1);
    IOFree(b, 4096);
    return err;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_drm_calls, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, xeaccel_drm_calls_sysctl, "A",
            "DRM user client calls per kind, WindowServer and the rest: count and kernel us (write 0 to reset)");
// </wtl>
class IOAccelXeGfxDRMClient : public IOUserClient {
    OSDeclareDefaultStructors(IOAccelXeGfxDRMClient)
    OSArray *fMaps = nullptr;
    IOLock *fOpenLock = nullptr;
    int fOpen[XG_DRM_MAX_OPEN];
    unsigned fNOpen = 0;
    IOReturn nodeOpen(IOExternalMethodArguments *a) {
        char node[64] = { 0 };
        if (a->scalarOutputCount != 2 || !a->structureInput || a->structureInputSize == 0 || a->structureInputSize > sizeof node)
            return kIOReturnBadArgument;
        memcpy(node, a->structureInput, a->structureInputSize);
        node[sizeof node - 1] = 0;
        if (!fOpenLock) { IOLock *l = IOLockAlloc(); if (!l || !OSCompareAndSwapPtr(nullptr, l, &fOpenLock)) { if (l) IOLockFree(l); } }
        if (!fOpenLock) return kIOReturnNoMemory;
        IOLockLock(fOpenLock);
        const bool room = fNOpen < XG_DRM_MAX_OPEN;
        IOLockUnlock(fOpenLock);
        int minor = -1, err = room ? nvXeDrmCall("xgDrmOpen", node, &minor) : EMFILE;
        if (err == 0) {
            IOLockLock(fOpenLock);
            if (fNOpen < XG_DRM_MAX_OPEN) fOpen[fNOpen++] = minor; else err = EMFILE;
            IOLockUnlock(fOpenLock);
            if (err) nvXeDrmCall("xgDrmClose", (void *)(uintptr_t)minor, nullptr);
        }
        const SInt64 n = err ? 0 : OSAddAtomic64(1, &gCntXeNodeless);
        if (err || n < 8 || (n & 0xff) == 0) { char nm[32] = { 0 }; proc_selfname(nm, sizeof nm);
            ALOG("nodeless DRM open of %s for %s (pid %d) -> %s errno %d (#%lld)", node, nm, proc_selfpid(), err ? "refused" : "minor", err ? err : minor, (long long)n + 1); }
        a->scalarOutput[0] = err ? 0 : (uint64_t)minor;
        a->scalarOutput[1] = (uint64_t)err;
        return kIOReturnSuccess;
    }
    int nodeClose(int minor) {
        bool mine = false;
        if (fOpenLock) {
            IOLockLock(fOpenLock);
            for (unsigned i = 0; i < fNOpen; i++)
                if (fOpen[i] == minor) { fOpen[i] = fOpen[--fNOpen]; mine = true; break; }
            IOLockUnlock(fOpenLock);
        }
        return mine ? nvXeDrmCall("xgDrmClose", (void *)(uintptr_t)minor, nullptr) : EBADF;
    }
    void nodeCloseAll() {
        for (;;) {
            int minor;
            if (!fOpenLock) return;
            IOLockLock(fOpenLock);
            if (!fNOpen) { IOLockUnlock(fOpenLock); return; }
            minor = fOpen[--fNOpen];
            IOLockUnlock(fOpenLock);
            nvXeDrmCall("xgDrmClose", (void *)(uintptr_t)minor, nullptr);
        }
    }
    IOReturn surfAlias(uint32_t id, uint64_t *addr, uint64_t *len) {
        if (!nvXeIsWindowServer() || !id) return kIOReturnNotPermitted;
        if (!gXeMapLock) { IOLock *l = IOLockAlloc(); if (!l || !OSCompareAndSwapPtr(nullptr, l, &gXeMapLock)) { if (l) IOLockFree(l); } }
        if (!gXeMapLock) return kIOReturnNoMemory;
        if (!gXeSurfRoot) {
            OSDictionary *m = serviceMatching("IOSurfaceRoot");
            if (m) { gXeSurfRoot = waitForMatchingService(m, 1000ULL * 1000 * 1000); m->release(); }
            if (!gXeSurfRoot) return kIOReturnNotReady;
        }
        void *surf = _ZN13IOSurfaceRoot13lookupSurfaceEjP4task(gXeSurfRoot, id, current_task());
        if (!surf) { OSAddAtomic64(1, &gCntXeAliasRefused); return kIOReturnNotFound; }
        IOMemoryDescriptor *md = (IOMemoryDescriptor *)_ZNK9IOSurface19getMemoryDescriptorEv(surf);
        IOMemoryMap *map = md ? md->createMappingInTask(current_task(), 0, kIOMapAnywhere) : nullptr;
        ((OSObject *)surf)->release();
        if (!map) { OSAddAtomic64(1, &gCntXeAliasRefused); return kIOReturnVMError; }
        IOLockLock(gXeMapLock);
        if (!fMaps) fMaps = OSArray::withCapacity(16);
        const bool kept = fMaps && fMaps->setObject(map);
        IOLockUnlock(gXeMapLock);
        *addr = map->getAddress(); *len = map->getLength();
        map->release();
        if (!kept) return kIOReturnNoMemory;
        const SInt64 n = OSAddAtomic64(1, &gCntXeAlias); OSAddAtomic64(1, &gCntXeAliasLive);
        if (n < 6 || (n & 0x3ff) == 0) ALOG("surface alias: surface %u -> %llu writable bytes at %#llx for WindowServer (#%lld)", id, *len, *addr, (long long)n + 1);
        return kIOReturnSuccess;
    }
    IOReturn surfUnalias(uint64_t addr) {
        if (!gXeMapLock) return kIOReturnNotFound;
        IOLockLock(gXeMapLock);
        IOReturn r = kIOReturnNotFound;
        for (unsigned i = 0; fMaps && i < fMaps->getCount(); i++) {
            IOMemoryMap *m = OSDynamicCast(IOMemoryMap, fMaps->getObject(i));
            if (m && m->getAddress() == addr) { fMaps->removeObject(i); r = kIOReturnSuccess; OSAddAtomic64(-1, &gCntXeAliasLive); break; }
        }
        IOLockUnlock(gXeMapLock);
        return r;
    }
public:
    void free() APPLE_KEXT_OVERRIDE {
        nodeCloseAll();
        if (fOpenLock) { IOLockFree(fOpenLock); fOpenLock = nullptr; }
        if (fMaps) { OSAddAtomic64(-(SInt64)fMaps->getCount(), &gCntXeAliasLive); fMaps->release(); fMaps = nullptr; }
        IOUserClient::free();
    }
    IOReturn clientClose() APPLE_KEXT_OVERRIDE { nodeCloseAll(); terminate(); return kIOReturnSuccess; }
    int fWs = -1;   // <wtl> the caller is WindowServer (1), another process (0), not asked yet (-1) </wtl>
    // <wtl> every call counted per kind (xeaccel_drm_calls), the work itself in externalMethodCounted
    IOReturn externalMethod(uint32_t sel, IOExternalMethodArguments *a, IOExternalMethodDispatch *d,
                            OSObject *t, void *r) APPLE_KEXT_OVERRIDE {
        if (fWs < 0) { char nm[32] = { 0 }; proc_selfname(nm, sizeof nm); fWs = !strcmp(nm, "WindowServer"); }
        const unsigned k = sel ? (sel < 7 ? 256 + sel : XG_DRM_KINDS - 1)
                               : (a && a->scalarInputCount == 3 ? (unsigned)(a->scalarInput[1] & 0xff) : XG_DRM_KINDS - 1);
        const uint64_t t0 = mach_absolute_time();
        const IOReturn ret = externalMethodCounted(sel, a, d, t, r);
        uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
        const unsigned row = fWs ? 0 : 1;
        OSAddAtomic64(1, &gXeDrmN[row][k]); OSAddAtomic64((SInt64)(ns / 1000), &gXeDrmUs[row][k]);
        return ret;
    }
    // </wtl>
    IOReturn externalMethodCounted(uint32_t sel, IOExternalMethodArguments *a, IOExternalMethodDispatch *,
                                   OSObject *, void *) {
        static IOService *res;
        // selector 1: WindowServer's surface pending/ready mark (surface id, pending). NVIDIA sends it on NVK's surface
        // escape, which ANV does not have; without it WindowServer waits for the GPU after every composite
        if (sel == 1) {
            if (a->scalarInputCount != 2 || a->scalarOutputCount != 1) return kIOReturnBadArgument;
            a->scalarOutput[0] = nvXeSurfMark((unsigned int)a->scalarInput[0], a->scalarInput[1] != 0);
            return kIOReturnSuccess;
        }
        // selector 4: WindowServer, about to draw into a panel surface again: returns once that surface is out of the
        // panel's queue (surface id -> 0 at once or after a wait, 1 the wait ran out)
        if (sel == 4) {
            if (a->scalarInputCount != 1 || a->scalarOutputCount != 1) return kIOReturnBadArgument;
            a->scalarOutput[0] = nvXePanelWait((unsigned int)a->scalarInput[0]);
            return kIOReturnSuccess;
        }
        // selector 2: a writable mapping of a surface's own pages (surface id -> address, length); 3 drops it (address)
        if (sel == 2) {
            if (a->scalarInputCount != 1 || a->scalarOutputCount != 2) return kIOReturnBadArgument;
            uint64_t ad = 0, ln = 0;
            IOReturn r = surfAlias((uint32_t)a->scalarInput[0], &ad, &ln);
            a->scalarOutput[0] = ad; a->scalarOutput[1] = ln;
            return r;
        }
        if (sel == 3) {
            if (a->scalarInputCount != 1) return kIOReturnBadArgument;
            return surfUnalias(a->scalarInput[0]);
        }
        // selector 5: open a node by name (structure: "dri/renderD128") -> minor, errno; 6 closes it (minor -> errno)
        if (sel == 5) return nodeOpen(a);
        if (sel == 6) {
            if (a->scalarInputCount != 1 || a->scalarOutputCount != 1) return kIOReturnBadArgument;
            a->scalarOutput[0] = (uint64_t)nodeClose((int)a->scalarInput[0]);
            return kIOReturnSuccess;
        }
        // selector 7: how a panel surface is laid out (surface id, 0 ask / 1 X tiles / 2 rows -> 0 not one, 1 rows, 2 X
        // tiles); only WindowServer, which draws them, may change it
        if (sel == 7) {
            if (a->scalarInputCount != 2 || a->scalarOutputCount != 1 || a->scalarInput[1] > 2) return kIOReturnBadArgument;
            if (a->scalarInput[1] && fWs != 1) return kIOReturnNotPermitted;
            a->scalarOutput[0] = nvXeTileCtl((unsigned)a->scalarInput[0], (unsigned)a->scalarInput[1]);
            return kIOReturnSuccess;
        }
        if (sel != 0 || a->scalarInputCount != 3 || a->scalarOutputCount != 1) return kIOReturnBadArgument;
        if (!res) { OSDictionary *m = serviceMatching("XeGfxResident"); if (m) res = waitForMatchingService(m, 1000ULL * 1000 * 1000); }
        if (!res) return kIOReturnNotAttached;
        int err = EIO;
        const OSSymbol *fn = OSSymbol::withCStringNoCopy("xgDrmIoctl");
        IOReturn r = res->callPlatformFunction(fn, false, (void *)(uintptr_t)a->scalarInput[0],
                                               (void *)(uintptr_t)a->scalarInput[1],
                                               (void *)(uintptr_t)a->scalarInput[2], &err);
        if (fn) fn->release();
        a->scalarOutput[0] = (uint64_t)err;
        return r;
    }
};
OSDefineMetaClassAndStructors(IOAccelXeGfxDRMClient, IOUserClient)
#endif

class NVAccel : public IOGraphicsAccelerator2 {
    OSDeclareDefaultStructors(NVAccel)
    NM_TAHOE_FWD(NVAccel)
    IOAccelNVRMCarrier *fCarriers[NV_CARRIERS] = { nullptr };
    unsigned            fCarrierNext = 0;
    unsigned            fCarrierLogged = 0;
public:
    IOBufferMemoryDescriptor *fStamps = nullptr; IORangeAllocator *fRanges[32] = {};
    uint64_t  getStampMemory(unsigned int *p) APPLE_KEXT_OVERRIDE {
        if (!fStamps) { fStamps = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, 16384, 4096); if (fStamps) { fStamps->prepare(); bzero(fStamps->getBytesNoCopy(), 16384); } }
        if (p) *p = fStamps ? 4096 : 0;
        ALOG("getStampMemory(%p) -> descriptor %p (%u stamps, 16 KB)", p, fStamps, p ? *p : 0); return (uint64_t)fStamps; }
    OSObject *newEventMachine() APPLE_KEXT_OVERRIDE { NVEventMachine *m = OSTypeAlloc(NVEventMachine); ALOG("newEventMachine -> %p (family inits it)", m); return m; }
    OSObject *newGPUTask(const char *who) {
        for (unsigned i = 0; i < 32; i++) if (!fRanges[i]) {
            fRanges[i] = IORangeAllocator::withRange(1ULL << 40, 4096);
            if (fRanges[i]) fRanges[i]->allocateRange(0, 0x100000);
        }
        NVTask *t = OSTypeAlloc(NVTask); bool ok = t && t->init(this, 1, fRanges);
        ALOG("%s -> %p init=%d", who, t, ok); if (t && !ok) { t->release(); t = nullptr; } return t; }
    OSObject *createUserGPUTask() APPLE_KEXT_OVERRIDE { return newGPUTask("createUserGPUTask"); }
    void populateAccelConfig(IOAccelConfig *c) APPLE_KEXT_OVERRIDE {
        uint8_t *p = reinterpret_cast<uint8_t *>(c);
        if (!p) { ALOG("populateAccelConfig(NULL) — nothing to do"); return; }
        if (((uintptr_t)p & 0xFFF) + 0x70 > 0x1000) {
            ALOG("populateAccelConfig(%p) — 0x70 bytes would cross out of this page; REFUSING to touch it", p);
            return;
        }
        ALOG("populateAccelConfig(%p) — what the FAMILY pre-filled, before we write a byte:", p);
        for (unsigned i = 0; i < 0x70; i += 8)
            ALOG("   cfg+0x%02x = 0x%016llx", i, *(const uint64_t *)(p + i));

        *(uint64_t *)(p + 0x00) = (uint64_t)(uintptr_t)"NVIDIAAccelerator";
        *(uint32_t *)(p + 0x08) = 0x30844300u;
        *(uint32_t *)(p + 0x0c) = 15u;
        *(uint32_t *)(p + 0x18) = 8u;
        *(uint32_t *)(p + 0x30) = 0x40004000u;
        *(uint32_t *)(p + 0x34) = 0x00008000u;
        *(uint32_t *)(p + 0x38) = 0x00008000u;
        *(uint8_t  *)(p + 0x44) = 0;
        *(uint8_t  *)(p + 0x46) = 1;
        *(uint8_t  *)(p + 0x47) = 1;
        *(uint64_t *)(p + 0x48) = 0x0000001F0000000FULL;
        *(uint64_t *)(p + 0x50) = 0x7FFFFFFF0000001FULL;
        *(uint64_t *)(p + 0x58) = 0x0000000C00000000ULL;
        *(uint32_t *)(p + 0x64) = 0x4Bu;
        *(uint32_t *)(p + 0x28) = kNvMaxFB;
        ALOG("populateAccelConfig(%p) — filled: AccelCaps=15, flags=0x30844300, maxtex=16384x16384, maxfb=%u written (cfg+0x2c left %u)",
             p, kNvMaxFB, *(const uint32_t *)(p + 0x2c));
    }
    bool      configureDevice(IOPCIDevice *pci) APPLE_KEXT_OVERRIDE { ALOG("configureDevice(%p) %04x:%04x — RM owns the card (NVRM.kext); nothing to do here yet", pci, pci ? pci->configRead16(0) : 0, pci ? pci->configRead16(2) : 0); return true; }
    void      teardownDevice(IOPCIDevice *pci) APPLE_KEXT_OVERRIDE { ALOG("teardownDevice(%p)", pci); }
    OSObject *createKernelGPUTask() APPLE_KEXT_OVERRIDE { return newGPUTask("createKernelGPUTask"); }
    OSObject *newDisplayPipe() APPLE_KEXT_OVERRIDE {
        NVDisplayPipe *p = OSTypeAlloc(NVDisplayPipe);
        if (!p) { ALOG("newDisplayPipe: OSTypeAlloc FAILED - the family will store this NULL unchecked"); return NULL; }
        ALOG("newDisplayPipe -> %p", p); return p; }
    OSObject *newDisplayMachine() APPLE_KEXT_OVERRIDE { NVDisplayMachine *d = OSTypeAlloc(NVDisplayMachine);
        fDM = d;
        ALOG("newDisplayMachine -> %p", d); return d; }
    OSObject *newGLContext() APPLE_KEXT_OVERRIDE { NVGLContext *c = OSTypeAlloc(NVGLContext); ALOG("newGLContext -> %p", c); return c; }
    OSObject *newCLContext() APPLE_KEXT_OVERRIDE { NVCLContext *c = OSTypeAlloc(NVCLContext); ALOG("newCLContext -> %p", c); return c; }
    OSObject *newSurface() APPLE_KEXT_OVERRIDE { NVSurface *o = OSTypeAlloc(NVSurface); ALOG("newSurface -> %p", o); return o; }
    OSObject *new2DContext() APPLE_KEXT_OVERRIDE { NV2DContext *c = OSTypeAlloc(NV2DContext); ALOG("new2DContext -> %p", c); return c; }
    OSObject *newVideoContext() APPLE_KEXT_OVERRIDE { NVVideoContext *c = OSTypeAlloc(NVVideoContext); ALOG("newVideoContext -> %p", c); return c; }
    OSObject *newSysMemory() APPLE_KEXT_OVERRIDE { NVSysMemory *m = OSTypeAlloc(NVSysMemory); ALOGV("newSysMemory -> %p", m); return m; }
    OSObject *newVidMemory() APPLE_KEXT_OVERRIDE { NVVidMemory *m = OSTypeAlloc(NVVidMemory); ALOGV("newVidMemory -> %p", m); return m; }
    OSObject *newResource() APPLE_KEXT_OVERRIDE { NVResource *r = OSTypeAlloc(NVResource); OSAddAtomic64(1, &gCntResNew); ALOGV("newResource -> %p", r); return r; }
    OSObject *newMemoryMap() APPLE_KEXT_OVERRIDE { NVMemoryMap *m = OSTypeAlloc(NVMemoryMap); ALOG("newMemoryMap -> %p", m); return m; }

    NVDisplayMachine *fDM = nullptr;
    IOPCIDevice *fPCI = nullptr;
    // GPU core temperature: BAR0 is mapped lazily on the first tick, never in start().
    IOMemoryMap        *fTempMap    = nullptr;
    volatile UInt32    *fTempRegs   = nullptr;
    IOTimerEventSource *fTempTimer  = nullptr;
    int                 fTempC      = 0;
    UInt32              fTempFails  = 0;
    bool                fTempLogged = false;
#ifdef NMX_XEGFX
    IOService          *fUtilSrc    = nullptr;   // XeGfx's resident service, kept for the boot
    unsigned            fUtilTick   = 0, fUtilPct[5] = {};
    unsigned long long  fUtilNow    = 0, fUtilBusy[5] = {};
#endif
    IONotifier *fFBNote = nullptr;
    IONotifier *fIntelNote = nullptr;
#ifdef NMX_XEGFX
    IONotifier *fHdmiEarlyNote = nullptr;
#endif
    IONotifier *fBootNote = nullptr;   // NMX_XEGFX: Apple's boot framebuffer on the iGPU
    static NVAccel *gAccel;
    IOService *fFB = nullptr;
    IOService *volatile fFBs[kNvMaxFB] = {};
    unsigned fFBRegistered = 0;
    IOLock *fRegLock = nullptr;
    OSObject *fMetalPlugin = nullptr;
    static bool fbPublished(void *target, void *ref, IOService *newService, IONotifier *note) {
        (void)ref; (void)note;
        NVAccel *me = (NVAccel *)target;
        if (!me || !newService) return true;
        unsigned idx = 0;
        OSNumber *num = OSDynamicCast(OSNumber, newService->getProperty("IOFBDependentIndex"));
        if (num) idx = num->unsigned32BitValue();
#ifdef NMX_XEGFX
        // the Intel panel is head 4 here, the slot the NVIDIA build gives another GPU's panel (the copy path); a boot
        // framebuffer on any other device is not ours
        if (me->fPCI && newService->getProvider() != me->fPCI) {
            ALOG("%s is on another device -- not ours", newService->getName());
            return true;
        }
        idx = 4;
#endif
        const char *what = "kept";
        if (idx >= kNvMaxFB) what = "OUT OF RANGE -- this head will get no pipe";
        else {
            newService->retain();
            if (OSCompareAndSwapPtr(nullptr, newService, (void *volatile *)&me->fFBs[idx])) OSBitOrAtomic(1u << idx, &gNvHeadsPublished);
            else { newService->release(); what = "DUPLICATE -- the first one keeps the slot"; }
        }
        newService->retain();
        if (idx == 0 && me->fFBs[0] == newService) {
            IOService *old;
            do { old = me->fFB; } while (!OSCompareAndSwapPtr(old, newService, (void *volatile *)&me->fFB));
            if (old == newService) newService->release();
            else if (old) {
                bool slotted = false;
                for (unsigned j = 0; j < kNvMaxFB; j++) if (me->fFBs[j] == old) slotted = true;
                ALOG("fFB: head 0 (%s) displaced %s, which published first (%s)", newService->getName(), old->getName(),
                     slotted ? "its extra reference returned" : "NOT slotted: keeping its reference rather than risk a reader");
                if (slotted) old->release();
            }
        // only head 0 may become the primary framebuffer: an Intel panel (index 4) publishing first became fFB (10-10 log:
        // "head 0 displaced NMIntelFB, which published first"), and on a laptop with nothing on the NVIDIA ports it stays
#ifdef NMX_XEGFX
        // over XeGfx there is no NVIDIA head 0: the Intel panel (head 4) is the primary framebuffer (N-243: register
        // and the copy path both stopped at "no framebuffer" with it only slotted)
        } else if (idx != 4 || !OSCompareAndSwapPtr(nullptr, newService, (void *volatile *)&me->fFB)) newService->release();
#else
        } else if (idx != 0 || !OSCompareAndSwapPtr(nullptr, newService, (void *volatile *)&me->fFB)) newService->release();
#endif
        unsigned before = me->fDM ? me->fDM->getFramebufferCount() : 0xFFFFFFFFu;
        ALOG("%s published -- display machine framebuffer count = %u (index %u %s)", newService->getName(), before, idx, what);
        if (gNvAccelArmed)
            ALOG("  index %u published AFTER the arm: it gets a pipe only when debug.xeaccelfb=3 is written again, "
                 "and WindowServer composites it only after a WindowServer restart", idx);
        else
            ALOG("  to register it:  sudo sysctl -w debug.xeaccelfb=1   (2 = re-run the family's own sweep)");
        return true;
    }
    // Headless GPU (laptops whose panel and outputs are all on the Intel or AMD GPU: issues #76, #106). NVKMS finds no
    // display, so no NVRMFB head ever publishes and the withheld MetalPluginName was never restored: Metal never offered
    // the card, although NVRM and NVK run it fine (#106: vkCreateInstance enumerates the GTX 1660 Ti). Apple's own
    // two-GPU MacBook Pros work this way: the integrated GPU drives every display and WindowServer, and the discrete GPU
    // is a second Metal device that apps choose and macOS copies their frames from. So when no head has published by the
    // deadline, the plugin name goes back on WITHOUT arming: apps get the NVIDIA device, and WindowServer (allow-listed
    // "!WindowServer" = only when armed) keeps the GPU that owns the display. Nothing here touches a display pipe or a
    // mode change. Boot-arg -nvaccelnoheadless keeps the old behaviour.
    // The check runs every few seconds rather than once at the deadline: on a laptop whose screen is on the other GPU,
    // NVKMS has listed this card's connectors, with none connected, about 7 s after start, and every app opened before
    // the plugin name comes back never sees the NVIDIA device (Ampere and Turing laptops reported "Metal device: no" at
    // first login while the name came back at 60 s). So the name goes back as soon as both are true: NVKMS reports no
    // display on any of this card's connectors, and another GPU's framebuffer already shows the desktop. A desktop whose
    // monitor is slow to wake has no other GPU's framebuffer and still waits for the deadline.
    static constexpr uint32_t kHeadlessDeadlineSec = 60;   // chosen: NVRMFB heads publish within ~20 s of start (#76 log)
    static constexpr uint32_t kHeadlessPollSec = 2;        // chosen: a small fraction of the ~7 s NVKMS takes to enumerate
    struct thread_call *fHeadlessCall = nullptr;
    uint32_t fHeadlessWaited = 0;
    // true when NVKMS enumerated this card's connectors (NVRMFB writes connected-displays on each display nub it
    // enumerates) and found a display on none of them
    static bool headlessNoDisplayHere() {
        bool seen = false, none = true;
        if (OSIterator *it = getMatchingServices(serviceMatching("NVRMDisplay"))) {
            while (OSObject *o = it->getNextObject()) {
                IOService *s = OSDynamicCast(IOService, o);
                OSNumber *cd = s ? OSDynamicCast(OSNumber, s->getProperty("connected-displays")) : nullptr;
                if (!cd) continue;
                seen = true;
                if (cd->unsigned32BitValue() > 0) none = false;
            }
            it->release();
        }
        return seen && none;
    }
    // the first framebuffer that is not one of this driver's heads; *other is set when it sits on another vendor's GPU
    static void headlessDisplayOwner(char *owner, size_t len, bool *other) {
        *other = false;
        OSIterator *it = getMatchingServices(serviceMatching("IOFramebuffer"));
        if (!it) return;
        while (OSObject *o = it->getNextObject()) {
            IOService *s = OSDynamicCast(IOService, o);
            if (!s || s->metaCast("NVRMNVDAFramebuffer")) continue;
            strlcpy(owner, s->getMetaClass()->getClassName(), len);
            // the Intel panel driver publishes as a head of this accelerator, so it is not another GPU's desktop here
            if (s->metaCast("NMIntelFB")) break;
            IORegistryEntry *e = s->getProvider();
            for (int up = 0; e && up < 8 && !e->metaCast("IOPCIDevice"); up++) e = e->getParentEntry(gIOServicePlane);
            OSData *v = e ? OSDynamicCast(OSData, e->getProperty("vendor-id")) : nullptr;
            if (v && v->getLength() >= 2) {
                const uint8_t *b = (const uint8_t *)v->getBytesNoCopy();
                *other = (uint16_t)(b[0] | (b[1] << 8)) != 0x10de;
            }
            break;
        }
        it->release();
    }
    void armHeadlessCheck() {
        int off = 0;
        if (PE_parse_boot_argn("-nvaccelnoheadless", &off, sizeof off)) { ALOG("headless check: off (-nvaccelnoheadless)"); return; }
        fHeadlessCall = thread_call_allocate(&NVAccel::headlessCheck, this);
        if (!fHeadlessCall) { ALOG("headless check: thread_call_allocate FAILED -- a GPU with no display stays hidden from Metal"); return; }
        fHeadlessWaited = 0;
        uint64_t when = 0;
        clock_interval_to_deadline(kHeadlessPollSec, kSecondScale, &when);
        thread_call_enter_delayed(fHeadlessCall, when);
        ALOG("headless check: armed, every %u s for up to %u s", kHeadlessPollSec, kHeadlessDeadlineSec);
    }
    static void headlessCheck(void *p0, void *) {
        NVAccel *me = (NVAccel *)p0;
        if (!me || me != gAccel) return;
        if (me->fRegLock) IOLockLock(me->fRegLock);
        const char *why = me->fFB ? "a display head published" : !me->fMetalPlugin ? "no plugin name to restore"
                        : me->getProperty("MetalPluginName") ? "the plugin name is already back" : nullptr;
        me->fHeadlessWaited += kHeadlessPollSec;
        if (why) {
            ALOG("headless check: not headless (%s) -- nothing to do", why);
        } else {
            // name the GPU that owns the display, so a log says which driver WindowServer is on
            char owner[64] = "none found";
            bool other = false;
            headlessDisplayOwner(owner, sizeof owner, &other);
            const bool early = other && headlessNoDisplayHere();
            if (!early && me->fHeadlessWaited < kHeadlessDeadlineSec) {
                uint64_t when = 0;
                clock_interval_to_deadline(kHeadlessPollSec, kSecondScale, &when);
                thread_call_enter_delayed(me->fHeadlessCall, when);
                if (me->fRegLock) IOLockUnlock(me->fRegLock);
                return;
            }
            // 2.5.3 field logs (desktops whose only GPU is this card): no head by the deadline and no other GPU showing the
            // desktop. With the name back, CoreDisplay asked this GPU's Metal plugin for WindowServer's device, the plugin
            // refuses WindowServer on a headless GPU, and WindowServer aborted at start ("Failed to create MetalDevice")
            // every ten seconds. With no other GPU there is no display to hand frames to, so the name stays withheld:
            // WindowServer runs unaccelerated on the firmware framebuffer and the desktop comes up, as before the check.
            if (!other && strcmp(owner, "NMIntelFB") != 0) {
                ALOG("headless check: no NVIDIA display head after %u s and no other GPU shows the desktop (%s) -- "
                     "MetalPluginName stays withheld so WindowServer starts on the firmware framebuffer",
                     me->fHeadlessWaited, owner);
                if (me->fRegLock) IOLockUnlock(me->fRegLock);
                return;
            }
            me->setProperty("MetalPluginName", me->fMetalPlugin);
            me->setProperty("NVAccelHeadless", kOSBooleanTrue);
            gNvHeadless = 1;
            ALOG("headless check: %s after %u s -- MetalPluginName restored WITHOUT arming: apps get "
                 "the NVIDIA Metal device, WindowServer stays on the display's GPU (%s)",
                 early ? "no display on any NVIDIA connector and another GPU shows the desktop" : "no NVIDIA display head, another GPU shows the desktop",
                 me->fHeadlessWaited, owner);
            // Not a good start for the boot guard: a card whose connectors carry no display clears the guard in the
            // framebuffer's own enumeration (nvrm-fb.cpp), with the connector list as evidence. Reaching this deadline
            // without that means the framebuffer never enumerated at all, which is a failure the guard must keep counting.
        }
        if (me->fRegLock) IOLockUnlock(me->fRegLock);
    }
    void deliverModeChange() {
        if (!fDM) return;
        uint8_t *dm = (uint8_t *)fDM;
        ALOG("  delivering display_mode_will_change/did_change (nest %u, pipes %u)",
             *(const volatile uint32_t *)(dm + 0x10c), *(const volatile uint32_t *)(dm + 0x108));
        fDM->display_mode_will_change(0);
        fDM->display_mode_did_change(0);
        reportPipeGates("after deliverModeChange");
    }
    void reportPipeGates(const char *when) {
        uint8_t accelFlags = *(const volatile uint8_t *)((const uint8_t *)this + 0xc78);
        ALOG("  GATES %s: accel+0xc78 = 0x%02x (enabled bit 0x2 %s)",
             when, accelFlags, (accelFlags & 0x2) ? "SET" : "CLEAR <- kIOReturnNotReady");
        if (!fDM) return;
        uint8_t *dm = (uint8_t *)fDM;
        uint32_t n = *(const volatile uint32_t *)(dm + 0x108);
        if (n > 8) { ALOG("  GATES %s: implausible pipe count %u -- not walking it", when, n); return; }
        for (uint32_t i = 0; i < n; i++) {
            uint8_t *p = *(uint8_t **)(dm + 0x88 + 8 * i);
            if (!p) { ALOG("  GATES %s: pipe %u is NULL", when, i); continue; }
            ALOG("  GATES %s: pipe %u active(+0x298) = %u, wsaaDefer(+0x282) = %u",
                 when, i, *(const volatile uint8_t *)(p + 0x298), *(const volatile uint8_t *)(p + 0x282));
        }
    }
    // true when the display machine already holds a pipe that drives this framebuffer
    bool familyHasPipeFor(const IOService *fb) {
        const uint8_t *dm = (const uint8_t *)fDM;
        unsigned n = fDM->getFramebufferCount();
        for (unsigned p = 0; p < n && p < 16; p++) {
            const uint8_t *pipe = *(const uint8_t *const volatile *)(dm + 0x88 + 8 * p);
            if (pipe && *(IOService *const volatile *)(pipe + 0x98) == fb) return true;
        }
        return false;
    }
    unsigned registerPendingLocked(const char *why, bool hdmiOnly=false) {
        unsigned added = 0;
        for (unsigned i = hdmiOnly?3u:0u; i < (hdmiOnly?4u:kNvMaxFB); i++) {
#ifdef NMX_XEGFX
            // External head 3 is explicitly bound after the primary head;
            // a normal registration sweep must never claim it by accident.
            if(i==3&&!hdmiOnly)continue;
#endif
            IOService *fb = fFBs[i];
            if (!fb) {
                // The Intel panel (index 4, NMIntelFB) does not wait for NVIDIA heads that never publish: a machine with one
                // monitor publishes only head 0, and the walk stopped there, so the Intel head got no pipe (measured 10-10,
                // published 0x11 registered 0x1). Pipes are found by their framebuffer pointer, not their number.
                if (gNvIgpu && i < 4 && ((gNvHeadsPublished >> 4) & 1)) { i = 3; continue; }
                if (gNvHeadsPublished >> i)
                    ALOG("  %s: index %u has not published (published 0x%x): stopping, so no head above it gets a pipe "
                         "this walk", why, i, gNvHeadsPublished);
                break;
            }
            if (fFBRegistered & (1u << i)) continue;
            if (i == 4 && !gNvIgpu) break;   // the Intel panel waits for debug.xeaccel_igpu=1
            // When the accelerator is up before WindowServer opens the framebuffer (a boot with no script), the family
            // adds the pipe by itself (measured 10-12: count 0 at start, 1 before this walk). Record that pipe: asking
            // again adds nothing, and the accelerator would never be marked armed.
            if (familyHasPipeFor(fb)) {
                ALOG("  %s: index %u already has a pipe from the family", why, i);
                fFBRegistered |= 1u << i;
                gNvHeadsRegistered = fFBRegistered;
                gNvHeadsPiped |= 1u << i;
                added++;
                continue;
            }
            unsigned b = fDM->getFramebufferCount();
            ALOG("  %s: calling found_framebuffer(%s index %u) -- count before %u", why, fb->getName(), i, b);
            fDM->found_framebuffer((IOFramebuffer *)fb);
            unsigned c = fDM->getFramebufferCount();
            fFBRegistered |= 1u << i;
            gNvHeadsRegistered = fFBRegistered;
            if (c != b + 1) {
                ALOG("  %s: index %u -- count went %u -> %u; the family did not add it (already known, or the cap "
                     "accel+0xcb0 = %u refused it). Stopping here so no later head takes this one's pipe number.",
                     why, i, b, c, *(const volatile uint32_t *)((const uint8_t *)this + 0xcb0));
                break;
            }
            uint8_t *dm = (uint8_t *)fDM;
            void *pipe = (b < 16) ? *(void *const volatile *)(dm + 0x88 + 8 * b) : nullptr;
            if (!pipe) {
                *(volatile uint32_t *)(dm + 0x108) = b;
                ALOG("  %s: index %u -- the family stored a NULL pipe in slot %u (0xe3b5, unchecked) and counted it; "
                     "count put back %u -> %u so no broadcast dereferences it (0xe320). This head gets no pipe this boot.",
                     why, i, b, c, fDM->getFramebufferCount());
                break;
            }
            IOService *pfb = *(IOService *const volatile *)((const uint8_t *)pipe + 0x98);
            if (pfb != fb) {
                ALOG("  %s: index %u -- pipe %u (%p) drives %p, not %s %p; keeping the pipe (it is real), stopping "
                     "the walk so no later head's pipe number is off by this one", why, i, b, pipe, pfb, fb->getName(), fb);
                break;
            }
            ALOG("  %s: index %u -> pipe %u (%p), count %u", why, i, b, pipe, c);
            gNvHeadsPiped |= 1u << i;
            added++;
        }
        return added;
    }
    void onCountGrewLocked() {
        deliverModeChange();
        publishArmedLocked();
    }
    void publishArmedLocked() {
        gNvAccelArmed = 1;
        // the same state as debug.xeaccelfb, for clients whose sandbox refuses sysctl reads (Safari's WebKit.GPU); that
        // sandbox reads only listed registry keys, and "IOGVA*" is one of its allowed prefixes
        setProperty("IOGVAXeGfxArmed", kOSBooleanTrue);
        if (fMetalPlugin && !getProperty("MetalPluginName")) {
            setProperty("MetalPluginName", fMetalPlugin);
            ALOG("  MetalPluginName restored -- a NEW process that asks Metal for this accelerator "
                 "can now load the plugin (already-running ones will not)");
        }
        if (!getProperty("IOGLBundleName")) {
            setProperty("IOGLBundleName", "AppleMetalOpenGLRenderer");
            ALOG("  IOGLBundleName=AppleMetalOpenGLRenderer -- NEW GL processes get a hardware renderer over Metal");
        }
        ALOG("  debug.xeaccelfb now reads 1 -- armed-only Metal clients may have a device THIS BOOT ONLY "
             "(heads published 0x%x, registered 0x%x, piped 0x%x)", gNvHeadsPublished, gNvHeadsRegistered, gNvHeadsPiped);
    }
    void registerFramebuffer(int how) {
        if (fRegLock) IOLockLock(fRegLock);
        registerFramebufferLocked(how);
        if (fRegLock) IOLockUnlock(fRegLock);
    }
    bool registerFramebufferLocked(int how, bool *deferArm=nullptr) {
        if (!fDM) { ALOG("registerFramebuffer(%d): no display machine", how); return false; }
        if (!fFB) { ALOG("registerFramebuffer(%d): no framebuffer has published yet", how); return false; }
        unsigned before = fDM->getFramebufferCount();
        ALOG("registerFramebuffer(%d): framebuffer count before = %u", how, before);
        unsigned piped = 0;
        if (how == 2) {
            if (before != 0) ALOG("  already %u -- refusing to re-run the family's sweep", before);
            else { ALOG("  re-running IOAccelDisplayMachine::start(pci) -- the family's own sweep"); fDM->start(fPCI); }
        } else {
            piped = registerPendingLocked("sysctl");
        }
        unsigned after = fDM->getFramebufferCount();
        ALOG("  framebuffer count after = %u", after);
        const bool changed=after>before||(piped&&!gNvAccelArmed);
#ifdef NMX_XEGFX
        if(XeHdmiBootBind::canDefer(deferArm!=nullptr,gNvAccelArmed,gNvScanout,gNvHeadsPiped,changed)){
            // Preserve the original one-head mode-change lock ordering.
            // Delay only Metal/armed visibility until the child is bound.
            deliverModeChange();
            *deferArm=true;return true;
        }
#endif
        if(changed){onCountGrewLocked();return true;}
        return false;
    }
    const OSSymbol *fSymAlloc = nullptr, *fSymFree = nullptr;
    IOReturn askFramebufferForVram(struct NVRMVramRequest *r, bool alloc) {
#ifdef NMX_XEGFX
        // the Intel GPU has no VRAM: "vidmem" is wired system memory with a CPU mapping. phys is a made-up, never
        // reused address that only names the allocation (the family wants one); nothing maps it, see the aperture
        if (alloc) {
            IOBufferMemoryDescriptor *b = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
                kIODirectionInOut | kIOMemoryKernelUserShared, r->size, 4096);
            if (!b) return kIOReturnNoMemory;
            if (b->prepare() != kIOReturnSuccess) { b->release(); return kIOReturnNoMemory; }
            r->handle = b; r->kva = b->getBytesNoCopy(); r->actualSize = b->getLength();
            r->phys = OSAddAtomic64((SInt64)((r->actualSize + 0x1fffff) & ~0x1fffffull), &gXeFakePhys);
            return kIOReturnSuccess;
        }
        if (IOBufferMemoryDescriptor *b = OSDynamicCast(IOBufferMemoryDescriptor, (OSObject *)r->handle)) {
            b->complete(); b->release();
        }
        return kIOReturnSuccess;
#endif
        if (!fFB) return kIOReturnNotAttached;
        if (!fSymAlloc) fSymAlloc = OSSymbol::withCStringNoCopy(NVRM_VRAM_FN_ALLOC);
        if (!fSymFree)  fSymFree  = OSSymbol::withCStringNoCopy(NVRM_VRAM_FN_FREE);
        const OSSymbol *fn = alloc ? fSymAlloc : fSymFree;
        if (!fn) return kIOReturnNoMemory;
        return fFB->callPlatformFunction(fn, false, r, nullptr, nullptr, nullptr);
    }
    IOReturn askFramebufferForScanout(struct NVRMVramRequest *r, IOService *fb = nullptr) {
        if (!fb) fb = fFB;
        if (!fb) return kIOReturnNotAttached;
        if (!fSymScanout) fSymScanout = OSSymbol::withCStringNoCopy(NVRM_VRAM_FN_SCANOUT);
        IOReturn ret = fb->callPlatformFunction(fSymScanout, false, r, nullptr, nullptr, nullptr);
#ifdef NMX_XEGFX
        // Apple's boot framebuffer on our iGPU does not speak the VRAM ABI: describe its scan-out from its own aperture
        // and current mode, a CPU mapping only, so frames take the copy path (NMIntelFB at boot left the panel on text)
        if (ret != kIOReturnSuccess && fb==fFB && !fb->metaCast("XeGfxIntelHDMIFramebuffer"))
            if (IOFramebuffer *ifb = OSDynamicCast(IOFramebuffer, fb)) ret = describeBootFramebuffer(ifb, r);
#endif
        return ret;
    }
#ifdef NMX_XEGFX
    IOMemoryMap *fBootFBMap = nullptr;
    IOPhysicalAddress fBootFBPhys = 0;
    // asked on every copied frame: filled once, then served from here. Each ask used to call into IONDRV outside its
    // gate ("_doStatus not gated"); the desktop ran two hours on the Intel GPU and then one CPU stopped answering
    // right after such a call (N-258, panic 00:17). The boot mode never changes under us.
    struct NVRMVramRequest fBootDesc = {};
    bool fBootDescOK = false;
    int fHdmiStage=XeHdmiPresent::Idle;
    volatile SInt32 fHdmiBusy=0;
    SInt32 fHdmiClosing=0;
    bool fHdmiBootBinding=false;
    uint32_t fHdmiEarlyCapture=0;
    uint32_t fHdmiPipeModeReceipt=XeHdmiPipeBoot::NotRun;
    // Match the actual child before initial AGDC enumeration. This is a
    // retained candidate only: the parent's completed prepare receipt is
    // still required to advance stage 1, and the family owns IOAccelTypes.
    static bool hdmiEarlyPublished(void *target,void *,IOService *child,IONotifier *) {
        auto *a=static_cast<NVAccel*>(target);
        if(!a||!child||a!=gAccel||gNvAccelArmed||
           __atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)||
           !OSCompareAndSwap(0,1,&a->fHdmiBusy))return true;
        struct Busy { volatile SInt32 *p; ~Busy(){OSCompareAndSwap(1,0,p);} } busy{&a->fHdmiBusy};
        auto *panel=a->fFBs[4];
        if(__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)||
           __atomic_load_n(&a->fHdmiStage,__ATOMIC_ACQUIRE)!=XeHdmiPresent::Idle||
           !panel||panel!=a->fFB||!XeHdmiConsumer::sameGroup(panel,child,a->fPCI))return true;
        child->retain();
        if(!OSCompareAndSwapPtr(nullptr,child,(void *volatile *)&a->fFBs[3])){
            child->release();return true;
        }
        __atomic_store_n(&a->fHdmiEarlyCapture,1u,__ATOMIC_RELEASE);
        OSBitOrAtomic(1u<<3,&gNvHeadsPublished);
        ALOG("HDMI early capture: real child retained, not admitted");
        return true;
    }
    bool isHdmiPipe(const void *pipe) const {
        IOService *fb=fFBs[3];
        return fb&&pipe&&*(IOService *const volatile *)((const uint8_t*)pipe+0x98)==fb;
    }
    volatile SInt32 fHdmiBootArmBusy=0;
    uint32_t fHdmiBootBindReceipt=XeHdmiBootBind::Off;
    void hdmiBootBindMark(unsigned v){
        __atomic_store_n(&fHdmiBootBindReceipt,v,__ATOMIC_RELEASE);
        ALOG("HDMI early bind receipt=%u",v);
    }
    bool hdmiTarget(const NVRMVramRequest &q) const {
        return fBootDescOK&&XeHdmiPresent::target((uintptr_t)q.kva,q.phys,q.actualSize,q.width,q.height,q.pitch,
            (uintptr_t)fBootDesc.kva,fBootDesc.phys,fBootDesc.actualSize);
    }
    static IOReturn hdmiBindGated(OSObject *o,void *boot,void *,void *,void *) {
        auto *a=gAccel; auto *fb=OSDynamicCast(IOService,o);
        if(!a||!fb||fb!=a->fFBs[3]||__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)||!a->fRegLock||!a->fDM||
           !XeHdmiBootBind::commandAllowed(gNvAccelArmed,boot==a,
               __atomic_load_n(&a->fHdmiBootBinding,__ATOMIC_ACQUIRE),gNvScanout,gNvHeadsPiped,2)||
           !XeHdmiConsumer::sameGroup(a->fFBs[4],fb,a->fPCI))return kIOReturnNotReady;
        NVRMVramRequest q{};q.version=NVRM_VRAM_ABI_VERSION;
        if(a->askFramebufferForScanout(&q,fb)!=kIOReturnSuccess||!a->hdmiTarget(q))return kIOReturnBadArgument;
        IOLockLock(a->fRegLock);
        if(!__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)&&!(gNvHeadsPiped&(1u<<3)))a->registerPendingLocked("Xe HDMI bind",true);
        const bool ok=!__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)&&(gNvHeadsPiped&(1u<<3))&&a->familyHasPipeFor(fb);
        IOLockUnlock(a->fRegLock);
        return ok?kIOReturnSuccess:kIOReturnNotReady;
    }
    void hdmiPipeModeMark(unsigned value){
        __atomic_store_n(&fHdmiPipeModeReceipt,value,__ATOMIC_RELEASE);
        ALOG("HDMI pipe mode receipt=%u",value);
    }
#ifdef NM_TAHOE
    // Only the exact B pipe, under its framebuffer gate. Do not broadcast
    // via fDM: that would enter A while holding B's gate. Existing family
    // virtual methods own the mode transition; never write private flags.
    static IOReturn hdmiPipeModeGated(OSObject *o,void *arg,void *,void *,void *) {
        auto *a=static_cast<NVAccel*>(arg);
        auto *fb=OSDynamicCast(IOService,o);
        if(!a||a!=gAccel||!fb||fb!=a->fFBs[3]||!a->fRegLock||!a->fDM||
           !XeHdmiConsumer::sameGroup(a->fFBs[4],fb,a->fPCI)||
           !XeHdmiPipeBoot::eligible(true,
              __atomic_load_n(&a->fHdmiBootBindReceipt,__ATOMIC_ACQUIRE)==XeHdmiBootBind::Bound,
              __atomic_load_n(&a->fHdmiEarlyCapture,__ATOMIC_ACQUIRE)==2,
              __atomic_load_n(&a->fHdmiStage,__ATOMIC_ACQUIRE)==XeHdmiPresent::Active,
              __atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE),gNvAccelArmed,gNvScanout,gNvHeadsPiped))
            return kIOReturnNotReady;
        NVRMVramRequest q{};q.version=NVRM_VRAM_ABI_VERSION;
        if(a->askFramebufferForScanout(&q,fb)!=kIOReturnSuccess||!a->hdmiTarget(q))return kIOReturnNotReady;
        IOLockLock(a->fRegLock);
        const auto *dm=(const uint8_t*)a->fDM;
        const unsigned n=a->fDM->getFramebufferCount();
        NVDisplayPipe *pipe=nullptr;unsigned matches=0;
        if(n==2)for(unsigned i=0;i<n;++i){
            auto *p=*(IOAccelDisplayPipe *const volatile *)(dm+0x88+8*i);
            if(p&&a->isHdmiPipe(p)){++matches;pipe=OSDynamicCast(NVDisplayPipe,p);}
        }
        if(!pipe||matches!=1||__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE)){
            IOLockUnlock(a->fRegLock);return kIOReturnNotReady;
        }
        const auto *raw=(const uint8_t*)pipe;
        const unsigned active=*(const volatile uint8_t*)(raw+0x298);
        const unsigned defer=*(const volatile uint8_t*)(raw+0x282);
        const unsigned nest=*(const volatile uint32_t*)(dm+0x10c);
        auto decision=XeHdmiPipeBoot::decide(active,defer,nest,matches,true);
        ALOG("HDMI only pipe before: active=%u defer=%u nest=%u decision=%u",active,defer,nest,unsigned(decision));
        if(decision==XeHdmiPipeBoot::Running){
            pipe->displayModeWillChange();
            pipe->displayModeDidChange();
            const unsigned after=*(const volatile uint8_t*)(raw+0x298);
            const unsigned deferred=*(const volatile uint8_t*)(raw+0x282);
            decision=XeHdmiPipeBoot::result(after,deferred);
            ALOG("HDMI only pipe after: active=%u defer=%u",after,deferred);
        }
        a->hdmiPipeModeMark(decision);
        IOLockUnlock(a->fRegLock);
        return kIOReturnSuccess;
    }
    void hdmiPipeModeOnce(IOService *fb){
        unsigned opt=0;
        if(!PE_parse_boot_argn("xeintelfbhdmiboot",&opt,sizeof opt)||opt!=1||
           __atomic_load_n(&fHdmiPipeModeReceipt,__ATOMIC_ACQUIRE)!=XeHdmiPipeBoot::NotRun||
           __atomic_load_n(&fHdmiBootBindReceipt,__ATOMIC_ACQUIRE)!=XeHdmiBootBind::Bound||
           __atomic_load_n(&fHdmiEarlyCapture,__ATOMIC_ACQUIRE)!=2)return;
        hdmiPipeModeMark(XeHdmiPipeBoot::Running);
        auto *wl=fb?fb->getWorkLoop():nullptr;
        if(!wl||wl->inGate()||wl->runAction(&NVAccel::hdmiPipeModeGated,fb,this)!=kIOReturnSuccess)
            hdmiPipeModeMark(XeHdmiPipeBoot::Refused);
    }
#endif
    // Explicit, boot-lifetime integration only. No rearm and no new MMIO in Accel.
    int hdmiCommand(int v) {return hdmiCommandInternal(v,false);}
    int hdmiCommandInternal(int v,bool bootBind) {
        if(v<0||v>3)return EINVAL;
        if(!OSCompareAndSwap(0,1,&fHdmiBusy))return EBUSY;
        struct Busy { volatile SInt32 *p; ~Busy(){OSCompareAndSwap(1,0,p);} } busy{&fHdmiBusy};
        const auto phase=(XeHdmiPresent::Stage)__atomic_load_n(&fHdmiStage,__ATOMIC_ACQUIRE);
        if(__atomic_load_n(&fHdmiClosing,__ATOMIC_ACQUIRE)||!XeHdmiPresent::can(phase,(unsigned)v))return EBUSY;
        IOService *panel=fFBs[4], *fb=fFBs[3];
        if(!panel||panel!=fFB||!fPCI||panel->getProvider()!=fPCI||!panel->metaCast("XeGfxIntelFramebuffer"))
            return ENXIO;
        if(v==0) {
            const auto r=fb?XeHdmiConsumer::call(panel,"xgHDMIStop",fb):kIOReturnSuccess;
            __atomic_store_n(&fHdmiStage,(int)(r==kIOReturnSuccess?XeHdmiPresent::Stopped:XeHdmiPresent::Blocked),__ATOMIC_RELEASE);
            return r==kIOReturnSuccess?0:EIO;
        }
        if(!XeHdmiBootBind::commandAllowed(gNvAccelArmed,bootBind,
            __atomic_load_n(&fHdmiBootBinding,__ATOMIC_ACQUIRE),gNvScanout,gNvHeadsPiped,(unsigned)v))return EBUSY;
        if(v==1) {
            if(fb&&__atomic_load_n(&fHdmiEarlyCapture,__ATOMIC_ACQUIRE)!=1)return EBUSY;
            IOService *child=nullptr;
            const auto r=XeHdmiConsumer::call(panel,"xgHDMIPrepare",&child);
            if(r!=kIOReturnSuccess)return EBUSY;
            // Reconcile the retained candidate with the parent's authoritative
            // completed publication. Never replace a different occupied slot.
            if(__atomic_load_n(&fHdmiClosing,__ATOMIC_ACQUIRE)||!XeHdmiConsumer::sameGroup(panel,child,fPCI)||
               (fb?fb!=child:!OSCompareAndSwapPtr(nullptr,child,(void *volatile *)&fFBs[3]))) {
                if(child){(void)XeHdmiConsumer::call(panel,"xgHDMIStop",child);child->release();}
                __atomic_store_n(&fHdmiStage,(int)XeHdmiPresent::Blocked,__ATOMIC_RELEASE);return EIO;
            }
            // If the early notification already owns the slot, return the
            // parent's extra retain. Otherwise transfer it into the slot.
            if(fb){child->release();__atomic_store_n(&fHdmiEarlyCapture,2u,__ATOMIC_RELEASE);
                ALOG("HDMI early capture: exact parent receipt confirmed");}
            OSBitOrAtomic(1u<<3,&gNvHeadsPublished);
            __atomic_store_n(&fHdmiStage,(int)XeHdmiPresent::Prepared,__ATOMIC_RELEASE);
            return 0;
        }
        IOService *current=XeHdmiConsumer::get(panel,fPCI);
        const bool same=current&&current==fb;
        if(current)current->release();
        if(!same)return EBUSY;
        if(v==2) {
            auto *wl=fb->getWorkLoop();
            if(!wl||wl->runAction(&NVAccel::hdmiBindGated,fb,bootBind?this:nullptr)!=kIOReturnSuccess)return EBUSY;
            __atomic_store_n(&fHdmiStage,(int)XeHdmiPresent::Bound,__ATOMIC_RELEASE);return 0;
        }
        if(!(gNvHeadsPiped&(1u<<3))||!fDM||!fRegLock||!getProperty("IOAccelDisplayPipeCapabilities"))return EBUSY;
        IOLockLock(fRegLock);const bool piped=familyHasPipeFor(fb);IOLockUnlock(fRegLock);
        if(!piped||XeHdmiConsumer::number(fb,"IOAccelIndex",UINT32_MAX)!=1||!fb->getProperty("IOAccelTypes"))return EBUSY;
        if(XeHdmiConsumer::call(panel,"xgHDMIActivate",fb)!=kIOReturnSuccess)return EBUSY;
        if(__atomic_load_n(&fHdmiClosing,__ATOMIC_ACQUIRE)){
            (void)XeHdmiConsumer::call(panel,"xgHDMIStop",fb);return EBUSY;
        }
        __atomic_store_n(&fHdmiStage,(int)XeHdmiPresent::Active,__ATOMIC_RELEASE);
#ifdef NM_TAHOE
        // Parent activation has returned and released the hardware lock.
        // A refusal here never retries the physical activation.
        hdmiPipeModeOnce(fb);
#endif
        return 0;
    }
    // XeGfxIntelFB 0.13 changes the desktop's size at the same address and pitch; it answers without entering IONDRV
    const OSSymbol *fSymModeSize = nullptr;
    unsigned fPanelLines = 0;             // what the scanline counts to, which is not the frame's height when it is scaled
    void bootFbMode(IOFramebuffer *ifb, struct NVRMVramRequest *r) {
        if (!fSymModeSize) fSymModeSize = OSSymbol::withCStringNoCopy("xgModeSize");
        uint32_t w = 0, h = 0, lines = 0;
        if (!ifb->metaCast("XeGfxIntelFramebuffer") || !fSymModeSize ||
            ifb->callPlatformFunction(fSymModeSize, false, &w, &h, &lines, nullptr) != kIOReturnSuccess ||
            !w || !h || (uint64_t)w * 4 > r->pitch || (uint64_t)h * r->pitch > r->actualSize) return;
        r->width = w; r->height = h; fPanelLines = lines;
    }
    IOReturn describeBootFramebuffer(IOFramebuffer *ifb, struct NVRMVramRequest *r) {
        if (fBootDescOK) {
            r->kva = fBootDesc.kva; r->phys = fBootDesc.phys; r->width = fBootDesc.width; r->height = fBootDesc.height;
            r->pitch = fBootDesc.pitch; r->actualSize = fBootDesc.actualSize; r->size = fBootDesc.size;
            bootFbMode(ifb, r);
            return kIOReturnSuccess;
        }
        IODisplayModeID mode = 0; IOIndex depth = 0; IOPixelInformation pi = {};
        if (ifb->getCurrentDisplayMode(&mode, &depth) != kIOReturnSuccess ||
            ifb->getPixelInformation(mode, depth, kIOFBSystemAperture, &pi) != kIOReturnSuccess) {
            ALOG("boot framebuffer %s: no current mode / pixel information", ifb->getName());
            return kIOReturnNotReady;
        }
        if (!fBootFBMap) {
            IODeviceMemory *mem = ifb->getApertureRange(kIOFBSystemAperture);
            if (!mem) { ALOG("boot framebuffer %s: no system aperture", ifb->getName()); return kIOReturnNoMemory; }
            fBootFBPhys = mem->getPhysicalSegment(0, NULL, kIOMemoryMapperNone);   // not getPhysicalAddress(): with VT-d on that is a DMA address
            fBootFBMap = mem->map(kIOMapWriteCombineCache);
            mem->release();
            if (!fBootFBMap) { ALOG("boot framebuffer %s: aperture map failed", ifb->getName()); return kIOReturnNoMemory; }
        }
        r->kva = (void *)fBootFBMap->getVirtualAddress();
        // the aperture's real address: the family wants a scanout resource on the pipe before it marks it active and
        // sends transactions (N-253: phys 0 = CPU-only, no resource, pipe never active, no frames)
        r->phys = fBootFBPhys;
        r->width = pi.activeWidth; r->height = pi.activeHeight; r->pitch = pi.bytesPerRow;
        r->actualSize = fBootFBMap->getLength(); r->size = r->actualSize;
        ALOG("boot framebuffer %s: %u x %u pitch %u, %llu bytes at %p (CPU copy target)", ifb->getName(), r->width,
             r->height, r->pitch, (unsigned long long)r->actualSize, r->kva);
        fBootDesc.kva = r->kva; fBootDesc.phys = r->phys; fBootDesc.width = r->width; fBootDesc.height = r->height;
        fBootDesc.pitch = r->pitch; fBootDesc.actualSize = r->actualSize; fBootDesc.size = r->size;
        fBootDescOK = r->kva && r->pitch && r->height;
        bootFbMode(ifb, r);
        return kIOReturnSuccess;
    }
#endif
    const OSSymbol *fSymScanout = nullptr;
    IOService *pipeFramebuffer(const void *pipe, unsigned *idx) {
        if (!pipe) return nullptr;
        IOService *fb = *(IOService *const volatile *)((const uint8_t *)pipe + 0x98);
        if (!fb) return nullptr;
        for (unsigned i = 0; i < kNvMaxFB; i++)
            if (fFBs[i] == fb) { if (idx) *idx = i; return fb; }
        return nullptr;
    }
    IOService *fNVRM = nullptr;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
                           IOUserClient **handler) APPLE_KEXT_OVERRIDE {
#ifdef NMX_XEGFX
        if (type == 0x58474452u) {   // 'XGDR'
            IOService *carrier = nullptr;
            for (unsigned i = 0; i < NV_CARRIERS && !carrier; i++)
                carrier = fCarriers[(fCarrierNext + i) % NV_CARRIERS];
            fCarrierNext++;
            IOAccelXeGfxDRMClient *uc = OSTypeAlloc(IOAccelXeGfxDRMClient);
            if (!uc || !carrier || !uc->initWithTask(owningTask, securityID, type)) { if (uc) uc->release(); return kIOReturnNoResources; }
            if (!uc->attach(carrier)) { uc->release(); return kIOReturnInternalError; }
            if (!uc->start(carrier)) { uc->detach(carrier); uc->release(); return kIOReturnInternalError; }
            if (fUcLogged < 40) { fUcLogged++; ALOG("newUserClient('XGDR') -> DRM ioctl client for pid %d", proc_selfpid()); }
            *handler = uc;
            return kIOReturnSuccess;
        }
#endif
        if ((type & 0xFFFF0000u) != 0x4E560000u) {
            IOReturn fr = IOGraphicsAccelerator2::newUserClient(owningTask, securityID, type, handler);
            if (fUcLogged < 40) { fUcLogged++;
                ALOG("newUserClient(type %u / 0x%x) -> family returned 0x%x, client %s",
                     (unsigned)type, (unsigned)type, (unsigned)fr,
                     (handler && *handler) ? (*handler)->getMetaClass()->getClassName() : "(none)"); }
            return fr;
        }
#ifdef NMX_ACCEL
        // NVIDIA RM clients are NVK's; RADV and ANV talk to NMXGPU's DRM device nodes instead
        ALOG("newUserClient(0x%x): an NVIDIA RM client type on an AMD/Intel accelerator -- refused", type);
        return kIOReturnUnsupported;
#endif

        if (!fNVRM) {
            OSDictionary *m = serviceMatching("NVRM");
            if (m) fNVRM = waitForMatchingService(m, 100ULL * 1000 * 1000);
        }
        if (!fNVRM) { ALOG("newUserClient(0x%x): no NVRM service", type); return kIOReturnNotAttached; }

        const OSSymbol *fnSym = OSSymbol::withCStringNoCopy("nvNewAccelClient");
        if (!fnSym) return kIOReturnNoMemory;
        IOUserClient *uc = nullptr;
        IOReturn r = fNVRM->callPlatformFunction(fnSym, false, (void *)owningTask,
                                                 (void *)(uintptr_t)(type & 0xFFFFu), &uc, nullptr);
        fnSym->release();
        if (r != kIOReturnSuccess || !uc) { ALOG("newUserClient(0x%x): NVRM refused (0x%x)", type, r); return r ? r : kIOReturnNoResources; }

        IOService *carrier = nullptr;
        for (unsigned i = 0; i < NV_CARRIERS && !carrier; i++)
            carrier = fCarriers[(fCarrierNext + i) % NV_CARRIERS];
        fCarrierNext++;
        if (!carrier) {
            ALOG("newUserClient(0x%x): NO CARRIER available -- refusing rather than attaching to the "
                 "accelerator, which sleeps at ~1019 children", type);
            uc->release(); return kIOReturnNoResources;
        }
        if (!uc->attach(carrier))  { ALOG("newUserClient(0x%x): attach failed", type); uc->release(); return kIOReturnInternalError; }
        if (!uc->start(carrier))   { ALOG("newUserClient(0x%x): start failed", type); uc->detach(carrier); uc->release(); return kIOReturnInternalError; }
        ALOG("newUserClient(0x%x) -> %s on the ACCELERATOR (rm type %u)", type, uc->getMetaClass()->getClassName(), type & 0xFFFFu);
        *handler = uc;
        return kIOReturnSuccess;
    }
    // Delivering the mode takes the accelerator's lock and then, in getAttributeExt, the framebuffer controller's gate.
    // WindowServer takes them the other way round: IOFramebuffer::open() holds the gate and its notifications want the
    // accelerator's lock. When the boot thread landed inside open(), both waited for each other and the boot stopped at the
    // logo (2026-12-21). So the gate comes first here too.
    static IOReturn triggerGated(OSObject *, void *how, void *defer, void *, void *) {
        triggerLocked((int)(intptr_t)how,static_cast<bool*>(defer));
        return kIOReturnSuccess;
    }
#ifdef NMX_XEGFX
    static IOReturn finishHdmiBootArmGated(OSObject *,void *arg,void *,void *,void *){
        auto *a=static_cast<NVAccel*>(arg);
        if(!a||a!=gAccel||!a->fRegLock||__atomic_load_n(&a->fHdmiClosing,__ATOMIC_ACQUIRE))
            return kIOReturnNotReady;
        IOLockLock(a->fRegLock);
        if(!gNvAccelArmed)a->publishArmedLocked();
        IOLockUnlock(a->fRegLock);return kIOReturnSuccess;
    }
#endif
    static void triggerFromSysctl(int how) {
        if (!gAccel) { ALOG("sysctl debug.xeaccelfb=%d but no NVAccel is running", how); return; }
#ifdef NMX_XEGFX
        IOService *fb = gAccel->fFBs[4];
        IOWorkLoop *wl = fb ? fb->getWorkLoop() : nullptr;
        if(wl){
            auto *a=gAccel;
            if(__atomic_load_n(&a->fHdmiBootArmBusy,__ATOMIC_ACQUIRE))return;
            unsigned boot=0,native=0;
            const bool opt=PE_parse_boot_argn("xeintelfbhdmiboot",&boot,sizeof boot)&&boot==1;
            const bool profile=PE_parse_boot_argn("xeintelfbhdmi",&native,sizeof native)&&native==1;
            IOService *prepared=nullptr;
            // Do not nest workloop gates. This entry is the existing primary
            // sysctl arm; only collect a child already registered by V52A.
            if(how>=3&&XeHdmiBootBind::eligible(opt,profile,a->fRegLock!=nullptr,!wl->inGate(),
                                      gNvAccelArmed,(unsigned)how,true))
                prepared=XeHdmiConsumer::get(fb,a->fPCI);
            if(!prepared){wl->runAction(&NVAccel::triggerGated,fb,(void*)(intptr_t)how);return;}
            if(!OSCompareAndSwap(0,1,&a->fHdmiBootArmBusy)){prepared->release();return;}
            bool deferred=false;
            a->retain();
            wl->runAction(&NVAccel::triggerGated,fb,(void*)(intptr_t)how,&deferred);
            // Primary gate and registration lock have returned. Collect and
            // bind using the existing child workloop action, before publishing
            // Metal plugin/armed. Primary mode-change has already run under its gate.
            if(deferred){
                a->hdmiBootBindMark(XeHdmiBootBind::Deferred);
                __atomic_store_n(&a->fHdmiBootBinding,true,__ATOMIC_RELEASE);
                const int p=a->hdmiCommandInternal(1,true);
                if(!p)a->hdmiBootBindMark(XeHdmiBootBind::Prepared);
                const int b=p?p:a->hdmiCommandInternal(2,true);
                a->hdmiBootBindMark(b?XeHdmiBootBind::Refused:XeHdmiBootBind::Bound);
                __atomic_store_n(&a->fHdmiBootBinding,false,__ATOMIC_RELEASE);
                // Always complete normal primary arm even if external bind
                // refused. No second mode-change or cross-framebuffer gate nesting.
                if(wl->runAction(&NVAccel::finishHdmiBootArmGated,fb,a)!=kIOReturnSuccess)
                    a->hdmiBootBindMark(XeHdmiBootBind::FinishRefused);
            }
            OSCompareAndSwap(1,0,&a->fHdmiBootArmBusy);
            prepared->release();a->release();return;
        }
#endif
        triggerLocked(how);
    }
    static void triggerLocked(int how,bool *deferArm=nullptr) {
        if (how >= 4) gNvAperture = 1;
        if (how >= 3) {
            gNvScanout = 1;
            ALOG("  level %d: registering any published head that has no pipe yet", how);
            if (gAccel->fRegLock) IOLockLock(gAccel->fRegLock);
            if (gAccel->registerFramebufferLocked(1,deferArm))
                ALOG("sysctl debug.xeaccelfb=%d: scanout registration %s",how,
                     deferArm&&*deferArm?"deferred Metal/armed publication for HDMI boot bind":"delivered mode-change");
            else {
                ALOG("sysctl debug.xeaccelfb=%d: scanout-backed display pipe ENABLED, re-delivering the mode change", how);
                gAccel->deliverModeChange();
            }
            if (gAccel->fRegLock) IOLockUnlock(gAccel->fRegLock);
            return;
        }
        gAccel->registerFramebuffer(how);
    }
    static void enableFromHook(const char *why) {
        if (!gAccel) return;
        gAccel->enableAccelerator();
        gAccel->fEnableCount++;
        ALOG("enableAccelerator() from %s (call #%u)", why, gAccel->fEnableCount);
        gAccel->setProperty("NVAccelEnabledFrom", why);
        gAccel->setProperty("NVAccelEnableCount", gAccel->fEnableCount, 32);
    }
    unsigned fEnableCount = 0;
    unsigned fUcLogged = 0;
    virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE {
        ALOG("probe(%s) score %d", provider ? provider->getName() : "?", score ? (int)*score : 0);
        if (IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider)) {
            const unsigned cls = pci->configRead8(0x0B), sub = pci->configRead8(0x0A);
            const unsigned ven = pci->configRead16(0x00), dev = pci->configRead16(0x02);
#ifdef NMX_ACCEL
            static const char *const kind = "AMD/Intel";
            if (cls != 0x03 || (ven != 0x1002 && ven != 0x8086)) {
#else
            static const char *const kind = "NVIDIA";
            if (cls != 0x03 || (sub != 0x00 && sub != 0x02) || ven != 0x10de || dev < 0x0020) {
#endif
                ALOG("%04x:%04x class %02x.%02x is not an %s display device we support - not claiming",
                     ven, dev, cls, sub, kind);
                return NULL;
            }
            ALOG("%s display device %04x:%04x class %02x.%02x - claiming", kind, ven, dev, cls, sub);
        }
        return IOGraphicsAccelerator2::probe(provider, score);
    }
    virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE {
#ifndef NMX_XEGFX
        // -nvoff and its boot guard belong to the NVIDIA driver; the Intel accelerator over XeGfx starts regardless
        { if (nvrm_driver_off()) return false; }
#endif
#ifdef NMX_ACCEL
        // NMXGPU decides which AMD/Intel GPUs are driven (nmxamd=1 / nmxintel=1 / nullmoth-gpu); this accelerator only
        // starts on a device it has claimed, so a GPU macOS drives itself never gets a second accelerator
        // No waiting here: NMXGPU attaches from a thread once the disks with its firmware are mounted, and mounting waits
        // for matching to settle - a start() that blocked matching for the claim would hold the boot at the logo. NMXGPU
        // re-runs matching on the device (registerService) after it sets nmxgpu-claimed, which offers it here again.
        if (IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider)) {
            if (pci->getProperty("nmxgpu-claimed") != kOSBooleanTrue) {
                ALOG("NMXGPU has not claimed %04x:%04x yet - not starting now; offered again when it does",
                     pci->configRead16(0x00), pci->configRead16(0x02));
                return false;
            }
            ALOG("NMXGPU drives %04x:%04x - starting", pci->configRead16(0x00), pci->configRead16(0x02));
        }
#else
        uint32_t gate = 0;
        if (!PE_parse_boot_argn("nvaccel", &gate, sizeof gate) || !gate) { ALOG("boot-arg nvaccel=1 absent: NOT starting (boot-loop guard)"); return false; }
        if (IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider)) {
            unsigned waited = 0;
            while (pci->getProperty("nvrm-claimed") != kOSBooleanTrue && waited < 300) { IOSleep(100); waited++; }
            if (pci->getProperty("nvrm-claimed") != kOSBooleanTrue) {
                ALOG("NVRM never claimed %04x:%04x in 30 s - NOT starting the accelerator on a GPU with no RM",
                     pci->configRead16(0x00), pci->configRead16(0x02));
                return false;
            }
            ALOG("NVRM owns %04x:%04x (waited %u ms) - starting", pci->configRead16(0x00), pci->configRead16(0x02), waited * 100);
        }
#endif
        ALOG("start(%s): calling IOGraphicsAccelerator2::start — the family's own bring-up", provider ? provider->getName() : "?");
        bool r = IOGraphicsAccelerator2::start(provider);
        ALOG("IOGraphicsAccelerator2::start -> %d", r);
        if (r) {
            // Tells the Metal plugin that NVResource::pageoff waits for a surface WindowServer's GPU is still writing
            // (nvSurfWaitReady). Only then does the plugin mark WindowServer's surfaces newest in VRAM at commit; with an
            // accelerator that does not wait, that mark would let a CPU lock or a copied present read a surface before
            // its pixels landed, so the plugin keeps marking them after the GPU finishes.
            setProperty("NVAccelSurfaceWait", 1ULL, 32);
            registerService(); ALOG("registerService() called — Metal can now find MetalPluginName=%s", "NVMTLDriver");
            gAccel = this; gEnableAccel = &NVAccel::enableFromHook;
            for (unsigned i = 0; i < NV_CARRIERS; i++) {
                IOAccelNVRMCarrier *c = OSTypeAlloc(IOAccelNVRMCarrier);
                if (!c) break;
                if (!c->init()) { c->release(); break; }
                if (!c->attach(this)) { c->release(); break; }
                if (!c->start(this)) { c->detach(this); c->release(); break; }
                fCarriers[i] = c;
            }
            { unsigned n = 0; for (unsigned i = 0; i < NV_CARRIERS; i++) if (fCarriers[i]) n++;
              ALOG("user-client carriers: %u of %u ready (each holds ~1019 clients before "
                   "IOService::attach starts sleeping)", n, (unsigned)NV_CARRIERS); }
            enableFromHook("start");
            fPCI = OSDynamicCast(IOPCIDevice, provider);
            startTemperature();
            ALOG("display machine framebuffer count after the family sweep = %u", fDM ? fDM->getFramebufferCount() : 0xFFFFFFFFu);
            fRegLock = IOLockAlloc();
            ALOG("multi-head: up to %u heads, registration lock %p%s", kNvMaxFB, fRegLock,
                 fRegLock ? "" : " -- NULL: two sysctl writers could interleave a registration");
#if defined(NMX_XEGFX)
            // over XeGfx the Intel GPU owns the built-in panel: NMIntelFB publishes it as head 4 and WindowServer
            // composites here once debug.xeaccelfb=1 registered it; frames reach the panel through the CPU copy path
            nvaccelInstallSysctl();
            gNvHeadless = 0;
            // debug.xeaccel_dual as it stands at start (0 or 1; absent = automatic), for clients whose sandbox refuses
            // sysctl reads (WebKit.GPU); a later sysctl write reaches only processes that can read the sysctl
            if (gXeDual >= 0) setProperty("IOGVAXeGfxDual", (unsigned long long)gXeDual, 32);
            // VP9: VideoToolbox reports a VP9 hardware decoder (VTIsHardwareDecodeSupported, which WebKit asks once, early)
            // only while some decoder registers vp09 as hardware; Apple's AppleGVAVPXDecoder does when the registry has
            // IOGVAXDecode, from the start of every process. Ours (libnmxvt, Vulkan Video) is rated above it and decodes.
            // -xegfxnovp9 leaves it out.
            { int off = 0; if (!PE_parse_boot_argn("-xegfxnovp9", &off, sizeof off)) setProperty("IOGVAXDecode", "2"); }
            // -xegfxairplay: AirPlay mirroring encodes H.264 without ever listing the Metal devices, so our encoder is not there.
            // While IOGVACodec is somewhere in the registry, VideoToolbox lists them for each H.264 session, and that loads the
            // plugin. It is on the PCI device, not here: VideoToolbox looks for it from the Metal device down, and finding it
            // there would mean a VA driver bundle, which we do not have.
            { int on = 0; if (PE_parse_boot_argn("-xegfxairplay", &on, sizeof on) && getProvider()) getProvider()->setProperty("IOGVACodec", "XeGfx"); }
            ALOG("Intel accelerator over XeGfx: watching for NMIntelFB (head 4); register with sysctl debug.xeaccelfb=1");
            if (OSDictionary *im = serviceMatching("NMIntelFB")) {
                fIntelNote = addMatchingNotification(gIOFirstPublishNotification, im, &NVAccel::fbPublished, this, nullptr, 0);
                im->release();
            }
            // without NMIntelFB the panel stays on Apple's boot framebuffer (IONDRVFramebuffer) on this same iGPU
            if (OSDictionary *bm = serviceMatching("IONDRVFramebuffer")) {
                fBootNote = addMatchingNotification(gIOFirstPublishNotification, bm, &NVAccel::fbPublished, this, nullptr, 0);
                bm->release();
            }
            unsigned boot=0,native=0;
            if(PE_parse_boot_argn("xeintelfbhdmiboot",&boot,sizeof boot)&&boot==1&&
               PE_parse_boot_argn("xeintelfbhdmi",&native,sizeof native)&&native==1) {
                if(OSDictionary *hm=serviceMatching("XeGfxIntelHDMIFramebuffer")){
                    fHdmiEarlyNote=addMatchingNotification(gIOFirstPublishNotification,hm,&NVAccel::hdmiEarlyPublished,this,nullptr,0);
                    hm->release();
                }
            }
            OSDictionary *fbm = nullptr;
#elif defined(NMX_ACCEL)
            // AMD/Intel: the Metal device is for apps; WindowServer draws into NMXGPU's framebuffer, and the plugin copies
            // finished frames into the IOSurfaces it reads (the headless path NVIDIA laptops use)
            nvaccelInstallSysctl();
            gNvHeadless = 1;
            setProperty("NMXAccelHeadless", kOSBooleanTrue);
            ALOG("AMD/Intel accelerator up: Metal device for apps, frames copied to the framebuffer WindowServer draws");
            OSDictionary *fbm = nullptr;
#else
            OSDictionary *fbm = serviceMatching("NVRMNVDAFramebuffer");
#endif
            if (fbm) {
                fFBNote = addMatchingNotification(gIOFirstPublishNotification, fbm, &NVAccel::fbPublished, this, nullptr, 0);
                fbm->release();
                ALOG("watching for NVRMFramebuffer to publish -> notifier %p", fFBNote);
                // a laptop whose built-in panel is on the Intel GPU: NMIntelFB publishes as head 4 of this accelerator
                if (OSDictionary *im = serviceMatching("NMIntelFB")) {
                    fIntelNote = addMatchingNotification(gIOFirstPublishNotification, im, &NVAccel::fbPublished, this, nullptr, 0);
                    im->release();
                    ALOG("watching for an Intel built-in panel (NMIntelFB) -> notifier %p", fIntelNote);
                }
                nvaccelInstallSysctl();
                if (getProperty("MetalPluginName")) {
                    OSObject *mp = getProperty("MetalPluginName"); if (mp) mp->retain();
                    fMetalPlugin = mp;
                    removeProperty("MetalPluginName");
                    ALOG("MetalPluginName withheld -- nothing will load the Metal plugin until "
                         "`sysctl -w debug.xeaccelfb=1` puts it back, and a reboot takes it away again");
                    armHeadlessCheck();
                }
            } else ALOG("serviceMatching(NVRMFramebuffer) returned NULL -- cannot watch for the framebuffer");
        }
        return r;
    }
    // ---- GPU core temperature ------------------------------------------------
    // Published into our own PerformanceStatistics as "Temperature(C)", the key iStat Menus
    // shows on the GPU panel. NVAccel already owns the IOPCIDevice, so no second kext and no
    // helper process are involved: that is the whole point of doing it here.
    void startTemperature() {
        if (fTempTimer || !fPCI) return;
        IOWorkLoop *wl = getWorkLoop();
        if (!wl) { ALOG("temperature: no work loop -- no temperature will be published"); return; }
        fTempTimer = IOTimerEventSource::timerEventSource(this, &NVAccel::tempTimerFired);
        if (!fTempTimer) { ALOG("temperature: timerEventSource FAILED"); return; }
        if (wl->addEventSource(fTempTimer) != kIOReturnSuccess) {
            ALOG("temperature: addEventSource FAILED");
            fTempTimer->release(); fTempTimer = nullptr; return;
        }
        fTempTimer->setTimeoutMS(kNvTempFirstMs);
#ifdef NMX_XEGFX
        ALOG("utilization: GPU busy time from XeGfx, published every %u ms", kNvTempIntervalMs);
#else
        ALOG("temperature: will read TSENS 0x%05x every %u ms", kNvTsensOffset, kNvTempIntervalMs);
#endif
    }

    void stopTemperature() {
        if (fTempTimer) {
            fTempTimer->cancelTimeout();
            if (IOWorkLoop *wl = getWorkLoop()) wl->removeEventSource(fTempTimer);
            fTempTimer->release(); fTempTimer = nullptr;
        }
        if (fTempMap) { fTempMap->release(); fTempMap = nullptr; }
        fTempRegs = nullptr;
    }

    static void tempTimerFired(OSObject *owner, IOTimerEventSource *sender) {
        (void)sender;
        // Registered with `this` as the owner, so the cast cannot fail; OSDynamicCast is not
        // used because it needs the complete class, and this body sits inside the class.
        NVAccel *me = (NVAccel *)owner;
        if (!me) return;
        me->sampleTemperature();
        if (me->fTempTimer) me->fTempTimer->setTimeoutMS(kNvTempIntervalMs);
    }

#ifdef NMX_XEGFX
    // The Intel GPU has no TSENS register; this timer publishes how busy the GPU is instead, under the names activity
    // monitors read. The figure covers about 1 s; in between, the last one goes back if the family replaced the dictionary.
    void sampleTemperature() {
        unsigned long long now = 0, busy[5] = {}, mem = 0;
        if (!fUtilSrc)
            if (OSDictionary *m = serviceMatching("XeGfxResident")) { fUtilSrc = copyMatchingService(m); m->release(); }
        const OSSymbol *fn = fUtilSrc ? OSSymbol::withCStringNoCopy("xgBusy") : nullptr;
        if (!fn) return;
        if (++fUtilTick >= 4 || !fUtilNow) {
            fUtilTick = 0;
            if (fUtilSrc->callPlatformFunction(fn, false, &now, busy, &mem, nullptr) == kIOReturnSuccess) {
                if (fUtilNow && now > fUtilNow)
                    for (unsigned i = 0; i < 5; i++) {
                        const unsigned long long d = busy[i] > fUtilBusy[i] ? (busy[i] - fUtilBusy[i]) * 100 / (now - fUtilNow) : 0;
                        fUtilPct[i] = d > 100 ? 100 : (unsigned)d;
                    }
                fUtilNow = now;
                for (unsigned i = 0; i < 5; i++) fUtilBusy[i] = busy[i];
            }
        }
        fn->release();
        unsigned dev = 0;
        for (unsigned i = 0; i < 5; i++) if (fUtilPct[i] > dev) dev = fUtilPct[i];
        OSDictionary *cur = OSDynamicCast(OSDictionary, getProperty("PerformanceStatistics"));
        OSNumber *old = cur ? OSDynamicCast(OSNumber, cur->getObject("Device Utilization %")) : nullptr;
        if (old && fUtilTick) return;
        OSDictionary *d = cur ? OSDynamicCast(OSDictionary, cur->copyCollection()) : OSDictionary::withCapacity(8);
        if (!d) return;
        const struct { const char *key; unsigned v; } k[] = { {"Device Utilization %", dev},
            {"Renderer Utilization %", fUtilPct[0] > fUtilPct[4] ? fUtilPct[0] : fUtilPct[4]},
            {"GPU Video Engine Utilization %", fUtilPct[2] > fUtilPct[3] ? fUtilPct[2] : fUtilPct[3]} };
        for (const auto &e : k) if (OSNumber *n = OSNumber::withNumber((unsigned long long)e.v, 32)) { d->setObject(e.key, n); n->release(); }
        setProperty("PerformanceStatistics", d);
        d->release();
    }
#else
    void sampleTemperature() {
        if (!fTempRegs) {
            fTempMap = fPCI->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, 0);
            if (!fTempMap) { ALOG("temperature: BAR0 map FAILED -- giving up"); return; }
            fTempRegs = (volatile UInt32 *)fTempMap->getVirtualAddress();
            if (!fTempRegs) { ALOG("temperature: BAR0 has no virtual address -- giving up"); return; }
        }
        UInt32 raw = fTempRegs[kNvTsensOffset / 4];
        unsigned val = (raw & kNvTsensValueMask) >> 8;
        // A GPU in a low power state can answer 0xffffffff, and 0 means the sensor has not been
        // clocked yet: both fall outside the range and are left unpublished rather than guessed.
        if (raw == 0xffffffffu || val < kNvTempMinC || val > kNvTempMaxC) {
            if (fTempFails++ == 0)
                ALOG("temperature: TSENS raw=0x%08x outside %u..%u C -- not publishing",
                     raw, kNvTempMinC, kNvTempMaxC);
            return;
        }
        fTempFails = 0;
        if (!fTempLogged) { fTempLogged = true; ALOG("temperature: first reading raw=0x%08x -> %u C", raw, val); }
        fTempC = (int)val;
        publishTemperature((unsigned)fTempC);
    }
#endif

    // Read-copy-modify-write: the family keeps 70-odd keys in this dictionary and replaces it
    // wholesale every 0.25-2 s, so the copy is taken from whatever is in it at this moment.
    void publishTemperature(unsigned c) {
        OSDictionary *cur = OSDynamicCast(OSDictionary, getProperty("PerformanceStatistics"));
        OSDictionary *d = cur ? OSDynamicCast(OSDictionary, cur->copyCollection()) : nullptr;
        if (!d) { d = OSDictionary::withCapacity(8); if (!d) return; }
        OSNumber *n = OSNumber::withNumber((unsigned long long)c, 32);
        if (n) { d->setObject("Temperature(C)", n); n->release(); setProperty("PerformanceStatistics", d); }
        d->release();
    }

    virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE {
        ALOG("stop");
#ifdef NMX_XEGFX
        __atomic_store_n(&fHdmiClosing,1,__ATOMIC_RELEASE);
        if(fHdmiEarlyNote){fHdmiEarlyNote->remove();fHdmiEarlyNote=nullptr;}
        const auto stopped=fFBs[3]&&fFBs[4]?XeHdmiConsumer::call(fFBs[4],"xgHDMIStop",fFBs[3]):kIOReturnSuccess;
        __atomic_store_n(&fHdmiStage,(int)(stopped==kIOReturnSuccess?XeHdmiPresent::Stopped:XeHdmiPresent::Blocked),__ATOMIC_RELEASE);
#endif
        stopTemperature();
        IOGraphicsAccelerator2::stop(provider);
    }
    virtual IOReturn callPlatformFunction(const OSSymbol *fn, bool wait, void *p1, void *p2, void *p3, void *p4) APPLE_KEXT_OVERRIDE;
};
OSDefineMetaClassAndStructors(NVAccel, IOGraphicsAccelerator2)
NVAccel *NVAccel::gAccel = nullptr;

IOAccelMemory *NVDisplayPipe::initFramebufferResource(unsigned int index, IOAccelResource2 *res)
{
#ifdef NMX_XEGFX
    OSIncrementAtomic64(&gCntPipeInit);
#endif
#ifdef NMX_XEGFX
    if(auto *a=NVAccel::gAccel)if(a->isHdmiPipe(this))OSIncrementAtomic64(&gHdmiR2Init);
#endif
    if (!gNvScanout) {
        ALOG("NVDisplayPipe::initFramebufferResource(index %u): scanout gate CLOSED -- returning NULL, "
             "which is the family's own default (sysctl debug.xeaccelfb=3 opens it)", index);
        return nullptr;
    }
    NVAccel *a = NVAccel::gAccel;
    if (!a || !res) { ALOG("NVDisplayPipe::initFramebufferResource: no accelerator or no resource"); return nullptr; }
    unsigned head = 0;
    IOService *fb = a->pipeFramebuffer(this, &head);
    if (!fb) {
        ALOG("NVDisplayPipe::initFramebufferResource(index %u): pipe %p drives framebuffer %p, which is none of ours -- "
             "refusing (never head 0's pages: that IS the bug)", index, this,
             *(void *const volatile *)((const uint8_t *)this + 0x98));
        return nullptr;
    }

    struct NVRMVramRequest r;
    for (unsigned i = 0; i < sizeof r; i++) ((volatile unsigned char *)&r)[i] = 0;
    r.version = NVRM_VRAM_ABI_VERSION;
    IOReturn ret = a->askFramebufferForScanout(&r, fb);
#ifdef NMX_XEGFX
    if(head==3&&!a->hdmiTarget(r))return nullptr;
#endif
    if (ret == kIOReturnSuccess && r.kva && !r.phys) {
        // Another GPU's panel (NMIntelFB on a laptop without a MUX): its scanout is Intel memory with a CPU mapping and
        // no NVIDIA VRAM address. No vidmem may stand for it (addToAperture/getApertureMemoryDescriptor would hand
        // BAR1 offset 0 to the GPU), and none may be allocated in its place (fresh VRAM mapped here is the 10-10
        // os_map_kernel_space hang shape). NULL is the family's own default: frames reach this panel only through
        // performTransaction's copy into kva (debug.xeaccel_iop_ok_h4 counts them).
        ALOG("NVDisplayPipe::initFramebufferResource(head %u, index %u): CPU-only scanout %u x %u pitch %u (another GPU's "
             "panel) -- no framebuffer resource, frames are copied", head, index, r.width, r.height, r.pitch);
        return nullptr;
    }
    if (ret != kIOReturnSuccess || !r.phys || !r.actualSize) {
        ALOG("NVDisplayPipe::initFramebufferResource: framebuffer would not describe its scanout (0x%x)", (unsigned)ret);
        return nullptr;
    }

    OSObject *o = a->createVidMemory(nullptr, res, r.actualSize, nullptr);
    NVVidMemory *m = OSDynamicCast(NVVidMemory, o);
    if (!m) {
        ALOG("NVDisplayPipe::initFramebufferResource: createVidMemory gave %p, not an NVVidMemory", o);
        if (o) o->release();
        return nullptr;
    }
    m->fScanout = true;
    m->fPhys    = r.phys;
    m->fBytes   = r.actualSize;
#ifdef NMX_XEGFX
    m->fKva     = r.kva;
#endif
    *(volatile unsigned long long *)((unsigned char *)m + 0xc8) = r.phys;
    ALOG("NVDisplayPipe::initFramebufferResource(head %u, index %u, res %p) -> vidmem %p over the LIVE SCANOUT "
         "phys 0x%llx %u x %u pitch %u (%llu bytes)",
         head, index, res, m, (unsigned long long)r.phys, r.width, r.height, r.pitch,
         (unsigned long long)r.actualSize);
    return (IOAccelMemory *)m;
}

static NVVidMemory *nvres_vidmem(IOAccelResource2 *r)
{
    if (!r) return nullptr;
    OSObject *o = *(OSObject **)((unsigned char *)r + 0x88);
    return OSDynamicCast(NVVidMemory, o);
}

bool NVResource::addToAperture()
{
    NVVidMemory *m = nvres_vidmem(this);
    if (fApLogged < 4) { fApLogged++;
        ALOG("NVResource::addToAperture -> true (vidmem %p phys 0x%llx %llu bytes, already in BAR1)",
             m, m ? m->fPhys : 0ull, m ? m->fBytes : 0ull); }
    return m && m->fPhys && m->fBytes;
}

void NVResource::removeFromAperture() { }

void *NVResource::getApertureMemoryDescriptor(unsigned long long *a0)
{
    if (a0) *a0 = 0;
    if (!gNvAperture) {
        if (fApLogged < 4) { fApLogged++;
            ALOG("NVResource::getApertureMemoryDescriptor: aperture gate CLOSED -- returning nullptr "
                 "(sysctl debug.xeaccelfb=4 opens it)"); }
        return nullptr;
    }
    if (fApDesc) return fApDesc;
    NVVidMemory *m = nvres_vidmem(this);
    if (!m || !m->fPhys || !m->fBytes) {
        if (fApLogged < 8) { fApLogged++;
            ALOG("NVResource::getApertureMemoryDescriptor: no BAR1-backed vidmem at +0x88 (mem %p)", m); }
        return nullptr;
    }
#ifdef NMX_XEGFX
    // system memory: the buffer itself, never a device range over the made-up phys; the scanout is the real aperture
    if (m->fScanout) {
        IODeviceMemory *sd = IODeviceMemory::withRange((IOPhysicalAddress)m->fPhys, (IOPhysicalLength)m->fBytes);
        if (sd) fApDesc = sd;
        return fApDesc;
    }
    if (IOBufferMemoryDescriptor *b = OSDynamicCast(IOBufferMemoryDescriptor, (OSObject *)m->fRmHandle)) {
        b->retain(); fApDesc = b; return fApDesc;
    }
    return nullptr;
#endif
    IODeviceMemory *d = IODeviceMemory::withRange((IOPhysicalAddress)m->fPhys, (IOPhysicalLength)m->fBytes);
    if (!d) { ALOG("NVResource::getApertureMemoryDescriptor: IODeviceMemory::withRange(0x%llx, %llu) FAILED",
                   m->fPhys, m->fBytes); return nullptr; }
    fApDesc = d;
    if (fApLogged < 8) { fApLogged++;
        ALOG("NVResource::getApertureMemoryDescriptor -> %p over BAR1 phys 0x%llx (%llu bytes), offset 0",
             d, m->fPhys, m->fBytes); }
    return fApDesc;
}

static void nvSVForgetResource(NVResource *resource);

void NVResource::free()
{
    nvSVForgetResource(this);
    if (fApDesc) { fApDesc->release(); fApDesc = nullptr; }
    OSAddAtomic64(1, &gCntResFree);
    IOAccelResource2::free();
}

// 1 = a surface keeps its VRAM across the family's deallocPhysical/allocPhysical (see deallocPhysical).
static int gVmSticky = 1;
static SInt64 gCntVmParked, gCntVmUnparked, gCntVmParkReleased;

bool NVVidMemory::allocPhysical()
{
    if (fScanout) {
        if (!fPhys || !fBytes) { ALOG("NVVidMemory::allocPhysical(%p): scanout with no address", this); return false; }
        *(volatile unsigned long long *)((unsigned char *)this + 0xc8) = fPhys;
        ALOG("NVVidMemory::allocPhysical(%p): SCANOUT phys 0x%llx (%llu bytes) -- already backed, nothing allocated",
             this, fPhys, fBytes);
        return true;
    }
    if (fRmHandle) {
        ALOG("NVVidMemory::allocPhysical(%p): already backed by 0x%llx (%llu bytes) -- false, as AMD's does",
             this, fPhys, fBytes);
        return false;
    }
    const unsigned long long want = *(const volatile unsigned long long *)((const unsigned char *)this + 0x40);
    if (!want) { ALOG("NVVidMemory::allocPhysical(%p): length at +0x40 is 0 -- nothing to back", this); return false; }
    if (!NVAccel::gAccel) { ALOG("NVVidMemory::allocPhysical(%p): no accelerator", this); return false; }
    if (fParkHandle) {
        if (fParkBytes >= want) {
            fRmHandle = fParkHandle; fKva = fParkKva; fPhys = fParkPhys; fBytes = fParkBytes; fAllocationCookie = fParkCookie;
            fParkHandle = nullptr; fParkKva = nullptr; fParkPhys = fParkBytes = fParkCookie = 0;
            *(volatile unsigned long long *)((unsigned char *)this + 0xc8) = fPhys;
            OSAddAtomic64(1, &gCntVmUnparked);
            return true;
        }
        releaseParked();   // the resource grew: its old VRAM cannot hold it
    }

    struct NVRMVramRequest r;
    for (unsigned i = 0; i < sizeof r; i++) ((volatile unsigned char *)&r)[i] = 0;
    r.version = NVRM_VRAM_ABI_VERSION;
    r.size    = want;
    IOReturn ret = NVAccel::gAccel->askFramebufferForVram(&r, true);
    if (ret != kIOReturnSuccess || !r.handle || !r.phys) {
        // A full BAR1 window refuses every frame (~100/s on a 256 MB BAR1, a third of everything the machine logs:
        // #387). Same throttle as the framebuffer's nvAllocVram: the first eight, then every 256th with the count;
        // debug.xeaccel_vm_refused keeps the exact total.
        const SInt64 nRefused = OSAddAtomic64(1, &gCntVmRefused) + 1;
        if (nRefused <= 8 || (nRefused & 255) == 0)
            ALOG("NVVidMemory::allocPhysical(%p): %llu bytes REFUSED by the framebuffer (0x%x, #%lld)",
                 this, want, (unsigned)ret, (long long)nRefused);
        // once per boot: how much of the window this side holds as sticky parks (kept across the family's dealloc)
        static volatile SInt32 said = 0;
        if (OSCompareAndSwap(0, 1, &said))
            ALOG("VRAM refused: %lld allocs (%lld bytes), %lld deallocs (%lld bytes), %lld parked now",
                 (long long)gCntVmAlloc, (long long)gCntVmAllocBytes, (long long)gCntVmDealloc, (long long)gCntVmDeallocBytes,
                 (long long)(gCntVmParked - gCntVmUnparked - gCntVmParkReleased));
        return false;
    }
    fRmHandle = r.handle; fKva = r.kva; fPhys = r.phys; fBytes = r.actualSize; fAllocationCookie = r.allocationCookie;
    OSAddAtomic64(1, &gCntVmAlloc); OSAddAtomic64((SInt64)fBytes, &gCntVmAllocBytes);
    *(volatile unsigned long long *)((unsigned char *)this + 0xc8) = fPhys;
    ALOGV("NVVidMemory::allocPhysical(%p): %llu bytes of REAL VRAM -- phys 0x%llx kva %p [BAR1 %llu]",
         this, fBytes, fPhys, fKva, r.mappedTotal);
    return true;
}

void NVVidMemory::deallocPhysical()
{
    if (fScanout) {
        ALOG("NVVidMemory::deallocPhysical(%p): SCANOUT -- not ours to free, only forgetting it", this);
        fPhys = 0; fBytes = 0; fScanout = false;
        *(volatile unsigned long long *)((unsigned char *)this + 0xc8) = 0;
        return;
    }
    if (!fRmHandle) return;
    OSAddAtomic64(1, &gCntVmDealloc); OSAddAtomic64((SInt64)fBytes, &gCntVmDeallocBytes);
    // The family frees a surface's VRAM after copying it back for the CPU, and backs the surface with new VRAM when the
    // GPU needs it again. The Metal plugin imported the old VRAM once and keeps drawing into it, so from then on the
    // display and every copy-back read new, never-written VRAM: black frames, and windows black until a drag made
    // WindowServer import the surface again. Parked instead, this VRAM is what the next allocPhysical hands back, so the
    // surface keeps the memory the plugin draws into. It is released when the resource goes away or outgrows it.
    if (gVmSticky) {
        releaseParked();
        fParkHandle = fRmHandle; fParkKva = fKva; fParkPhys = fPhys; fParkBytes = fBytes; fParkCookie = fAllocationCookie;
        OSAddAtomic64(1, &gCntVmParked);
    } else {
        releaseVram(fRmHandle, fKva, fBytes, fAllocationCookie);
    }
    fRmHandle = nullptr; fKva = nullptr; fPhys = 0; fBytes = 0; fAllocationCookie = 0;
    *(volatile unsigned long long *)((unsigned char *)this + 0xc8) = 0;
}

void NVVidMemory::releaseVram(void *handle, void *kva, unsigned long long bytes, unsigned long long cookie)
{
    struct NVRMVramRequest r;
    for (unsigned i = 0; i < sizeof r; i++) ((volatile unsigned char *)&r)[i] = 0;
    r.version = NVRM_VRAM_ABI_VERSION;
    r.handle = handle; r.kva = kva; r.actualSize = bytes; r.allocationCookie = cookie;
    if (NVAccel::gAccel) NVAccel::gAccel->askFramebufferForVram(&r, false);
}

void NVVidMemory::releaseParked()
{
    if (!fParkHandle) return;
    releaseVram(fParkHandle, fParkKva, fParkBytes, fParkCookie);
    fParkHandle = nullptr; fParkKva = nullptr; fParkPhys = fParkBytes = fParkCookie = 0;
    OSAddAtomic64(1, &gCntVmParkReleased);
}

void NVVidMemory::free()
{
    if (fRmHandle && !fScanout) {
        releaseVram(fRmHandle, fKva, fBytes, fAllocationCookie);
        fRmHandle = nullptr; fKva = nullptr; fPhys = 0; fBytes = 0; fAllocationCookie = 0;
    }
    releaseParked();
    IOAccelVidMemory::free();
}

class IOSurface {
public:
    IOMemoryDescriptor *getMemoryDescriptor() const;
    unsigned long long  getWidth() const;
    unsigned long long  getHeight() const;
    unsigned long long  getBytesPerRow() const;
    unsigned int        getPixelFormat() const;
    unsigned int        getSurfaceID() const;
};
// a table's floats are read as their bits: no floating point here
struct IOAccelDisplayPipeColorMatrix { unsigned int m[12]; };        // three rows of r, g, b, offset
class IOAccelDisplayPipeGammaTable2 {
public:
    unsigned int getTableCount() const;
    void getTableEntry(unsigned int, float *, float *, float *) const;
};
class IOAccelDisplayPipePreCSCLinearizationVID;
class IOAccelDisplayPipePostCSCGammaVID;
class IOAccelDisplayPipeTransaction2 {
public:
    IOSurface *getPlaneIOSurface(unsigned int, unsigned int) const;
    OSObject  *getPlaneResource(unsigned int, unsigned int) const;
    unsigned long long getTransactionOptions() const;
    unsigned long long getPlaneTransactionOptions(unsigned int) const;
    unsigned long long getTransactionDirtyBits() const;
    // what a transaction does not change, the family copies from the pipe's state, so these always answer what is in force
    IOAccelDisplayPipeColorMatrix  getPipeColorMatrix() const;
    IOAccelDisplayPipeGammaTable2 *getPipePreGammaTable() const;
    IOAccelDisplayPipeGammaTable2 *getPipePostGammaTable() const;
    IOAccelDisplayPipePreCSCLinearizationVID *getPipePreCSCLinearizationVID() const;
    IOAccelDisplayPipePostCSCGammaVID        *getPipePostCSCGammaVID() const;
};

static int    gNvIop = 0;
static SInt64 gCntIopOk, gCntIopFail, gCntIopEmpty, gCntIopSrcRes, gCntIopSrcSurf, gCntIopBlank;
static SInt64 gCntIopOkHead[kNvMaxFB];
static SInt64 gCntIopMultiPlane;
#define NVIOP_LOG_MAX 40
static unsigned gIopLogs = 0;
#define NVIOPLOG(fmt, ...) do { if (gIopLogs < NVIOP_LOG_MAX) { gIopLogs++; ALOG("iop: " fmt, ##__VA_ARGS__); } } while (0)
#define NVIOP_FAIL(rc, fmt, ...) do { OSAddAtomic64(1, &gCntIopFail); NVIOPLOG(fmt, ##__VA_ARGS__); return (rc); } while (0)

void NVDisplayPipe::iopDropSources()
{
    for (unsigned i = 0; i < kIopSrcSlots; i++) {
        NVIopSrc *e = &fIopSrc[i];
        if (e->map) { e->map->release(); e->map = nullptr; }
        if (e->md)  { e->md->complete(); e->md->release(); e->md = nullptr; }
        e->id = 0;
    }
}

void NVDisplayPipe::free()
{
    iopDropSources();
    IOAccelLegacyDisplayPipe::free();
}

const void *NVDisplayPipe::iopMapSurface(unsigned id, IOMemoryDescriptor *md, unsigned long long need)
{
    for (unsigned i = 0; i < kIopSrcSlots; i++)
        if (fIopSrc[i].md == md && fIopSrc[i].id == id && fIopSrc[i].map)
            return (fIopSrc[i].map->getLength() >= need) ? (const void *)fIopSrc[i].map->getVirtualAddress() : nullptr;
    if (md->getLength() < need) return nullptr;
    NVIopSrc *e = &fIopSrc[fIopNext % kIopSrcSlots]; fIopNext++;
    if (e->map) { e->map->release(); e->map = nullptr; }
    if (e->md)  { e->md->complete(); e->md->release(); e->md = nullptr; }
    e->id = 0;
    if (md->prepare() != kIOReturnSuccess) return nullptr;
    IOMemoryMap *m = md->map(kIOMapReadOnly);
    if (!m) { md->complete(); return nullptr; }
    md->retain(); e->md = md; e->map = m; e->id = id;
    NVIOPLOG("mapped source surface 0x%x (%llu bytes) into slot %u", id, (unsigned long long)m->getLength(), (fIopNext - 1) % kIopSrcSlots);
    return (const void *)m->getVirtualAddress();
}

#ifdef NMX_XEGFX
extern SInt64 gCntPipeInit, gCntPipeValidate, gCntPipeComplete, gCntPipePerform;
#define NVPIPE_CNT(v) OSIncrementAtomic64(&(v))
#else
#define NVPIPE_CNT(v) do { } while (0)
#endif
IOReturn NVDisplayPipe::validateTransaction(IOAccelDisplayPipeTransaction2 *)
{
    NVPIPE_CNT(gCntPipeValidate);
#ifdef NMX_XEGFX
    if(auto *a=NVAccel::gAccel)if(a->isHdmiPipe(this))OSIncrementAtomic64(&gHdmiR2Validate);
#endif
    return kIOReturnSuccess;
}

static bool nvAccelIopAsyncBusy(const void *pipe);
#ifdef NMX_XEGFX
// Frames the family has queued for a pipe and the panel does not show yet. Its queue takes four, WindowServer draws into
// three surfaces in turn and does not wait for the GPU: with the GPU busy it came round to a surface still queued and
// drew a newer frame over it, so the panel showed 41, 40, 44, 43. The plugin asks here (selector 4) before it commits
// work on a panel surface. submitTransaction runs when the family queues a frame, performTransaction when its turn comes,
// both on the pipe's work loop; a frame leaves the list when its copy is on the panel.
static struct { unsigned seq, sid; const void *pipe, *txn; } gXePanelQ[16];
static unsigned gXePanelSeq;
static IOLock *gXePanelLock;
static SInt64 gCntXePanelWaits, gCntXePanelTimeouts;
static int gXePanelWaitMaxUs;
static const unsigned kXePanelWaitMs = 1000;
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_queue_waits, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXePanelWaits, "times WindowServer waited for a surface still queued for the Intel panel");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_queue_timeouts, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXePanelTimeouts, "of those, waits that ran out (1 s)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_queue_us_max, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXePanelWaitMaxUs, 0, "longest of those waits, us (write 0 to reset)");
static IOLock *nvXePanelLock(void)
{
    if (!gXePanelLock) { IOLock *l = IOLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gXePanelLock)) IOLockFree(l); }
    return gXePanelLock;
}
static void nvXePanelQueued(const void *pipe, const void *txn, unsigned sid)
{
    IOLock *l = nvXePanelLock();
    if (!l || !sid) return;
    IOLockLock(l);
    unsigned k = 0;
    for (unsigned i = 0; i < 16; i++) { if (!gXePanelQ[i].seq) { k = i; break; } if (gXePanelQ[i].seq < gXePanelQ[k].seq) k = i; }
    if (!++gXePanelSeq) gXePanelSeq = 1;
    gXePanelQ[k].seq = gXePanelSeq; gXePanelQ[k].sid = sid; gXePanelQ[k].pipe = pipe; gXePanelQ[k].txn = txn;
    IOLockUnlock(l);
}
// txn's turn: the frames of its pipe queued before it are over, shown or not. Returns its place in the list, 0 if none.
static unsigned nvXePanelTurn(const void *pipe, const void *txn)
{
    IOLock *l = nvXePanelLock();
    if (!l || !txn) return 0;
    unsigned seq = 0; bool woke = false;
    IOLockLock(l);
    for (unsigned i = 0; i < 16; i++) if (gXePanelQ[i].seq && gXePanelQ[i].pipe == pipe && gXePanelQ[i].txn == txn && gXePanelQ[i].seq > seq) seq = gXePanelQ[i].seq;
    if (seq) for (unsigned i = 0; i < 16; i++) if (gXePanelQ[i].seq && gXePanelQ[i].pipe == pipe && gXePanelQ[i].seq < seq) { gXePanelQ[i].seq = 0; woke = true; }
    if (woke) IOLockWakeup(l, gXePanelQ, false);
    IOLockUnlock(l);
    return seq;
}
static void nvXePanelDone(unsigned seq)
{
    if (!seq || !gXePanelLock) return;
    IOLockLock(gXePanelLock);
    for (unsigned i = 0; i < 16; i++) if (gXePanelQ[i].seq == seq) gXePanelQ[i].seq = 0;
    IOLockWakeup(gXePanelLock, gXePanelQ, false);
    IOLockUnlock(gXePanelLock);
}
static unsigned nvXePanelWait(unsigned int id)
{
    IOLock *l = nvXePanelLock();
    if (!l || !id) return 0;
    const uint64_t start = mach_absolute_time(); uint64_t deadline = 0;
    clock_interval_to_deadline(kXePanelWaitMs, kMillisecondScale, &deadline);
    bool waited = false, ok = true;
    IOLockLock(l);
    for (;;) {
        unsigned i = 0;
        while (i < 16 && !(gXePanelQ[i].seq && gXePanelQ[i].sid == id)) i++;
        if (i == 16) break;
        if (mach_absolute_time() >= deadline) {   // a frame the family dropped (display off): forget the list, wait once
            for (i = 0; i < 16; i++) gXePanelQ[i].seq = 0;
            ok = false; break;
        }
        waited = true;
        IOLockSleepDeadline(l, gXePanelQ, deadline, THREAD_UNINT);
    }
    IOLockUnlock(l);
    if (waited) {
        uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
        if ((int)(ns / 1000) > gXePanelWaitMaxUs) gXePanelWaitMaxUs = (int)(ns / 1000);
        OSAddAtomic64(1, &gCntXePanelWaits);
        if (!ok) OSAddAtomic64(1, &gCntXePanelTimeouts);
    }
    return ok ? 0 : 1;
}
IOReturn NVDisplayPipe::submitTransaction(IOAccelDisplayPipeTransaction2 *txn)
{
    if(auto *a=NVAccel::gAccel)if(a->isHdmiPipe(this))OSIncrementAtomic64(&gHdmiR2Submit);
    const IOReturn r = IOAccelDisplayPipe::submitTransaction(txn);
    IOSurface *s = txn ? txn->getPlaneIOSurface(0, 0) : nullptr;
    if (s) nvXePanelQueued(this, txn, s->getSurfaceID());
    return r;
}
static bool nvXeSwapBusy(const void *pipe);
#endif
bool NVDisplayPipe::isTransactionComplete(IOAccelDisplayPipeTransaction2 *)
{
    NVPIPE_CNT(gCntPipeComplete);
#ifdef NMX_XEGFX
    if (nvXeSwapBusy(this)) return false;   // its worker signals the pipe when the copy is on the panel
#endif
    return gNvIop != 0 && !nvAccelIopAsyncBusy(this);
}

static void nvAccelSurfScanoutSync(IOSurface *s);
static bool nvAccelSurfCopyReady(IOSurface *s, unsigned head);
static bool nvAccelIopFlip(IOService *fb, unsigned head, IOSurface *s, void *pipe);
static bool nvSurfWaitReady(unsigned int id, unsigned waitMs = 100);
static void nvAccelIopHome(IOService *fb, unsigned head);
#ifdef NMX_XEGFX
// <wtl>
// The Intel panel scans out the very buffer a frame is copied into. A word-at-a-time copy took longer than the scan and
// ran at any point of it, so the panel showed the top of one frame over the bottom of the last: full-row bands while
// scrolling. The copy now starts in the pipe's vblank and runs as one bulk copy that stays ahead of the scan.
static int gIopVblSync = 1;
static int gIopCopyUs, gIopCopyUsMax, gIopVblWaitUs, gIopVblPipe = -1;
static int gIopVblSpinUs; static SInt64 gCntIopVblLate;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_vbl_spin_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopVblSpinUs, 0, "part of the last vblank wait spent spinning, us");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_vbl_late, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntIopVblLate, "frames copied after the sleep ran past the vblank");
static SInt64 gCntIopVblHit, gCntIopVblMiss;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_vblsync, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopVblSync, 0,
           "1 = copy an Intel panel frame at the start of its vblank, in one bulk copy; 0 = the old word copy at any time");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_copy_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCopyUs, 0, "last Intel panel frame copy, us");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_copy_us_max, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCopyUsMax, 0, "longest Intel panel frame copy, us (write 0 to reset)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_vbl_wait_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopVblWaitUs, 0, "last wait for the Intel pipe's vblank, us");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_vbl_pipe, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopVblPipe, 0, "Intel pipe whose scanline the copy follows (-1 none found)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_vbl_hit, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntIopVblHit, "Intel panel frames copied from the start of a vblank");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_vbl_miss, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntIopVblMiss, "Intel panel frames copied without a vblank (no pipe, or none within 25 ms)");
// I-119: clflush drops the source's cache lines before the copy, in case the GPU wrote around the CPU cache; cap reads
// a 384x384 crop of the panel framebuffer back after the next copy, so the panel can be checked without looking at it.
static int gIopClflush, gIopCapX, gIopCapY, gIopCapArm, gIopCapSeq;
static unsigned *gIopCapBuf;
static const unsigned kIopCap = 384;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_clflush, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopClflush, 0, "1 = flush the source surface from the CPU cache before each Intel panel copy");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_cap_x, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCapX, 0, "left edge of the panel crop, pixels");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_cap_y, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCapY, 0, "top edge of the panel crop, pixels");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_cap_arm, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCapArm, 0, "1 = crop after the next panel copy, 2 = just before it (what was on screen until then), 3 = after its vblank wait, before the copy, 4 = panel after the copy plus the source cap_delay_us later (capbuf2)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_cap_seq, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCapSeq, 0, "crops taken");
static int xeaccel_iop_capbuf_sysctl SYSCTL_HANDLER_ARGS
{
    if (!gIopCapBuf) return ENOENT;
    return SYSCTL_OUT(req, gIopCapBuf, (size_t)kIopCap * kIopCap * 4);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_iop_capbuf, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_iop_capbuf_sysctl, "S",
            "the last panel crop, BGRA, 384x384");
static void nvXeIopClflush(const volatile void *p, size_t n)
{
    for (uintptr_t a = (uintptr_t)p & ~63ul, e = (uintptr_t)p + n; a < e; a += 64) __asm__ volatile("clflush (%0)" :: "r"(a) : "memory");
    __asm__ volatile("mfence" ::: "memory");
}
static void nvXeIopCapture(const volatile unsigned *d, unsigned dpr, unsigned w, unsigned h, int when)
{
    if (gIopCapArm != when || !gIopCapBuf || w < kIopCap || h < kIopCap) return;
    const unsigned x0 = (unsigned)gIopCapX > w - kIopCap ? w - kIopCap : (unsigned)gIopCapX;
    const unsigned y0 = (unsigned)gIopCapY > h - kIopCap ? h - kIopCap : (unsigned)gIopCapY;
    for (unsigned y = 0; y < kIopCap; y++)
        for (unsigned x = 0; x < kIopCap; x++) gIopCapBuf[y * kIopCap + x] = d[(unsigned long)(y0 + y) * dpr + x0 + x];
    gIopCapArm = 0; OSIncrementAtomic(&gIopCapSeq);
}
// I-119: arm 4 crops the panel right after the copy, waits cap_delay_us, then crops the same spot of the source surface,
// to show whether the surface still changes after WindowServer swapped it.
static int gIopCapDelayUs = 8000;
static unsigned *gIopCapBuf2;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_cap_delay_us, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopCapDelayUs, 0, "arm 4: wait before the source crop, us (max 50000)");
static int xeaccel_iop_capbuf2_sysctl SYSCTL_HANDLER_ARGS
{
    if (!gIopCapBuf2) return ENOENT;
    return SYSCTL_OUT(req, gIopCapBuf2, (size_t)kIopCap * kIopCap * 4);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_iop_capbuf2, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_iop_capbuf2_sysctl, "S",
            "arm 4: the source surface crop taken cap_delay_us after the panel crop, BGRA, 384x384");
static void nvXeIopCapLater(const volatile unsigned *d, unsigned dpr, const volatile unsigned *s, unsigned spr, unsigned w, unsigned h)
{
    if (gIopCapArm != 4 || !gIopCapBuf || !gIopCapBuf2 || w < kIopCap || h < kIopCap) return;
    const unsigned x0 = (unsigned)gIopCapX > w - kIopCap ? w - kIopCap : (unsigned)gIopCapX;
    const unsigned y0 = (unsigned)gIopCapY > h - kIopCap ? h - kIopCap : (unsigned)gIopCapY;
    for (unsigned y = 0; y < kIopCap; y++)
        for (unsigned x = 0; x < kIopCap; x++) gIopCapBuf[y * kIopCap + x] = d[(unsigned long)(y0 + y) * dpr + x0 + x];
    const int us = gIopCapDelayUs < 0 ? 0 : gIopCapDelayUs > 50000 ? 50000 : gIopCapDelayUs;
    if (us >= 1000) IOSleep((unsigned)us / 1000); else if (us) IODelay((unsigned)us);
    for (unsigned y = 0; y < kIopCap; y++)
        for (unsigned x = 0; x < kIopCap; x++) gIopCapBuf2[y * kIopCap + x] = s[(unsigned long)(y0 + y) * spr + x0 + x];
    gIopCapArm = 0; OSIncrementAtomic(&gIopCapSeq);
}
// A clock on the screen, read from every frame copied to the panel. A test program draws two rows of 20 black or white
// cells (a counter in milliseconds, 18 pixels per cell, the rows 28 apart); for each copy the ring keeps what the surface
// said before and after it, what the panel showed until then, and the surface's id. A counter that goes back shows which
// step brought the old picture. Only 60 pixels are read: the 384x384 crop takes tens of milliseconds and changes the timing.
struct NVXeClk { uint64_t ns; uint32_t seq, sid, src[2], after, panel; };
static const unsigned kXeClk = 512;
static NVXeClk *gXeClk;
static int gXeClkOn, gXeClkX = 1557, gXeClkY = 54;
static unsigned gXeClkSeq;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_clk, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeClkOn, 0, "1 = read the test clock from every frame copied to the Intel panel");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_clk_x, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeClkX, 0, "middle of the clock's first cell, pixels");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_clk_y, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeClkY, 0, "middle of the clock's first row, pixels");
static int xeaccel_iop_clkbuf_sysctl SYSCTL_HANDLER_ARGS
{
    if (!gXeClk) return ENOENT;
    return SYSCTL_OUT(req, gXeClk, sizeof(NVXeClk) * kXeClk);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_iop_clkbuf, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_iop_clkbuf_sysctl, "S", "the last 512 clock readings");
// ~0 = not a clock: a cell that is neither black nor white, or a position outside the frame
static uint32_t nvXeClkRead(const volatile unsigned *p, unsigned ppr, unsigned w, unsigned h, unsigned row)
{
    const int x0 = gXeClkX, y = gXeClkY + (int)row * 28;
    if (x0 < 0 || y < 0 || (unsigned)y >= h || (unsigned)x0 + 19 * 18 >= w) return ~0u;
    uint32_t v = 0;
    for (unsigned i = 0; i < 20; i++) {
        const unsigned g = (p[(unsigned long)y * ppr + (unsigned)x0 + i * 18] >> 8) & 255;
        if (g > 70 && g < 185) return ~0u;
        if (g >= 185) v |= 1u << i;
    }
    return v;
}
static NVXeClk *nvXeClkBefore(const volatile unsigned *d, unsigned dpr, const volatile unsigned *s, unsigned spr, unsigned w, unsigned h, unsigned sid)
{
    if (!gXeClkOn || !gXeClk) return nullptr;
    NVXeClk *e = &gXeClk[gXeClkSeq % kXeClk];
    e->seq = 0; e->sid = sid; e->after = ~0u;
    e->src[0] = nvXeClkRead(s, spr, w, h, 0); e->src[1] = nvXeClkRead(s, spr, w, h, 1); e->panel = nvXeClkRead(d, dpr, w, h, 0);
    return e;
}
static void nvXeClkAfter(NVXeClk *e, const volatile unsigned *s, unsigned spr, unsigned w, unsigned h)
{
    if (!e) return;
    e->after = nvXeClkRead(s, spr, w, h, 0);
    absolutetime_to_nanoseconds(mach_absolute_time(), &e->ns);
    e->seq = ++gXeClkSeq;
}
static IOMemoryMap *gXeMmio;
// I-119: read-only window on the display registers (PSR, FBC, cursor and plane state the firmware left), 64 dwords
// from mmio_addr; nothing here writes MMIO.
static int gMmioAddr = 0x60800;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_mmio_addr, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gMmioAddr, 0, "first register of the mmio window");
static int xeaccel_mmio_win_sysctl SYSCTL_HANDLER_ARGS
{
    uint32_t v[64];
    if (!gXeMmio || gMmioAddr < 0 || (gMmioAddr & 3) || (uint64_t)gMmioAddr + sizeof v > gXeMmio->getLength()) return ENOENT;
    volatile uint32_t *r = (volatile uint32_t *)gXeMmio->getVirtualAddress();
    for (unsigned i = 0; i < 64; i++) v[i] = r[gMmioAddr / 4 + i];
    return SYSCTL_OUT(req, v, sizeof v);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_mmio_win, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_mmio_win_sysctl, "S", "64 registers from mmio_addr");
// I-119: the GOP maps the scanout buffer in the GGTT with PAT 0 (write-back); the display engine reads memory around
// that cache, so lines our copy keeps rewriting (around a moving cursor) reach the panel late. Writing 0-3 here moves
// the scanout's PTEs to that PAT index (1 = write-through, as i915 maps scanout); reading gives the first PTE's index.
static int xeaccel_fb_pat_sysctl SYSCTL_HANDLER_ARGS
{
    if (!gXeMmio || gXeMmio->getLength() < 0x1000000) return ENOENT;
    volatile uint32_t *r = (volatile uint32_t *)gXeMmio->getVirtualAddress();
    volatile uint64_t *gtt = (volatile uint64_t *)((volatile uint8_t *)r + 0x800000);
    const int p = gIopVblPipe < 0 ? 0 : gIopVblPipe;
    const uint32_t surf = r[(0x7019C + p * 0x1000) / 4] & ~0xfffu;
    const uint64_t bytes = (uint64_t)(r[(0x70188 + p * 0x1000) / 4] & 0x7ff) * 64 * (((r[(0x70190 + p * 0x1000) / 4] >> 16) & 0xfff) + 1);
    const uint32_t first = surf >> 12, n = (uint32_t)((bytes + 4095) >> 12);
    if (!n || (uint64_t)(first + n) * 8 > 0x800000) return EINVAL;
    int pat = (int)((gtt[first] >> 52) & 3);
    int err = sysctl_handle_int(oidp, &pat, 0, req);
    if (err || !req->newptr) return err;
    if (pat < 0 || pat > 3) return EINVAL;
    for (uint32_t i = 0; i < n; i++) {
        const uint64_t v = gtt[first + i];
        if (v & 1) gtt[first + i] = (v & ~(3ull << 52)) | ((uint64_t)pat << 52);
    }
    (void)gtt[first + n - 1];
    r[0x101008 / 4] = 1;   // GFX_FLSH_CNTL: GGTT TLB invalidate
    r[0xcee8 / 4] = 1;     // GuC TLB invalidate (GuC is on)
    ALOG("iop: scanout GGTT 0x%x, %u PTEs now PAT %d", surf, n, pat);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_fb_pat, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, 0, 0, xeaccel_fb_pat_sysctl, "I", "PAT index of the scanout buffer's GGTT entries (write 0-3)");

// I-119: read-only view of the eDP sink's DPCD (native AUX reads on AUX A, as i915 sends them on display 14), to
// compare the link/panel setup the GOP leaves with NVIDIA's. 256 bytes from dpcd_addr, then one status byte per 16:
// 0 ok, 1 timeout, 2 receive error, 3 not acked, 4 short reply.
static int gDpcdAddr;
static volatile SInt32 gDpcdBusy;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_dpcd_addr, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gDpcdAddr, 0, "first DPCD address of the dpcd window");
static int nvXeAuxRead16(volatile uint32_t *r, uint32_t addr, uint8_t *out)
{
    volatile uint32_t *ctl = &r[0x64010 / 4], *data = &r[0x64014 / 4];
    for (int tries = 0; tries < 3; tries++) {
        data[0] = (0x9u << 28) | ((addr & 0xfffff) << 8) | 15;   // native read, 16 bytes
        const uint32_t pw = *ctl & (1u << 19);                   // keep the power request the GOP set
        *ctl = pw | (1u << 31) | (1u << 30) | (1u << 28) | (3u << 26) | (1u << 25) | (4u << 20) | ((18 - 1) << 5) | (32 - 1);
        uint32_t st = 0;
        for (int us = 0; us < 10000; us += 10) { st = *ctl; if (!(st & (1u << 31))) break; IODelay(10); }
        *ctl = pw | (st & ((1u << 30) | (1u << 28) | (1u << 25)));  // clear done and error bits
        if (st & (1u << 31)) return 1;
        if (st & (1u << 28)) { IODelay(500); continue; }
        if (st & (1u << 25)) return 2;
        uint8_t b[20];
        for (int i = 0; i < 5; i++) { const uint32_t v = data[i]; b[4*i] = v >> 24; b[4*i+1] = v >> 16; b[4*i+2] = v >> 8; b[4*i+3] = v; }
        if ((b[0] >> 4) != 0) return 3;
        if (((st >> 20) & 0x1f) < 17) return 4;
        for (int i = 0; i < 16; i++) out[i] = b[1 + i];
        return 0;
    }
    return 1;
}
static int xeaccel_dpcd_sysctl SYSCTL_HANDLER_ARGS
{
    uint8_t buf[256 + 16];
    if (!gXeMmio || gXeMmio->getLength() < 0x80000 || gDpcdAddr < 0 || gDpcdAddr > 0xfff00) return ENOENT;
    if (!OSCompareAndSwap(0, 1, &gDpcdBusy)) return EBUSY;
    volatile uint32_t *r = (volatile uint32_t *)gXeMmio->getVirtualAddress();
    for (int c = 0; c < 16; c++) {
        for (int i = 0; i < 16; i++) buf[16 * c + i] = 0;
        buf[256 + c] = (uint8_t)nvXeAuxRead16(r, (uint32_t)gDpcdAddr + 16 * c, &buf[16 * c]);
    }
    gDpcdBusy = 0;
    return SYSCTL_OUT(req, buf, sizeof buf);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_dpcd, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_dpcd_sysctl, "S", "256 DPCD bytes from dpcd_addr, then 16 status bytes");

static int gXeSwapAsync = 1;
static int gXeSwapUs, gXeSwapUsMax;
static SInt64 gCntXeSwap, gCntXeSwapStuck, gCntXeSwapLost, gCntXeSwapSlow;
static const unsigned kXeSwapGpuWaitMs = 1000;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_async, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeSwapAsync, 0, "1 = Intel panel swaps wait and copy on a worker, 0 = on WindowServer's thread");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_async_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeSwapUs, 0, "last worker swap, hand-over to panel, us");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_async_us_max, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeSwapUsMax, 0, "longest worker swap, us (write 0 to reset)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_async_ok, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeSwap, "frames the worker copied to the Intel panel");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_async_stuck, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeSwapStuck, "swaps refused because the worker had not finished the last one");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_async_slow, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeSwapSlow, "worker frames whose composite took over 100 ms on the GPU");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_async_lost, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeSwapLost, "worker frames that did not reach the panel");
extern struct sysctl_oid sysctl__debug_xeaccel_flip_test, sysctl__debug_xeaccel_flip_test_ok, sysctl__debug_xeaccel_flip_test_refused;
extern struct sysctl_oid sysctl__debug_xeaccel_iop_xe_tile_ok, sysctl__debug_xeaccel_iop_xe_tile_copied;
extern struct sysctl_oid sysctl__debug_xeaccel_iop_xe_flip, sysctl__debug_xeaccel_iop_xe_flip_ok, sysctl__debug_xeaccel_iop_xe_flip_fallback, sysctl__debug_xeaccel_iop_xe_flip_busy, sysctl__debug_xeaccel_iop_xe_flip_us, sysctl__debug_xeaccel_iop_xe_flip_us_max;
extern struct sysctl_oid sysctl__debug_xeaccel_colour, sysctl__debug_xeaccel_colour_vid, sysctl__debug_xeaccel_colour_err, sysctl__debug_xeaccel_colour_dirty;
extern struct sysctl_oid sysctl__debug_xeaccel_iop_xe_flip_pause, sysctl__debug_xeaccel_iop_xe_flip_pauses, sysctl__debug_xeaccel_iop_xe_flip_pause_late;
static int gXeFlipPauseOn = 1;   // on by default since 28/12 (G15: 2.7 W less at 60 Hz, none at 120); boot-arg xegfxflippause=0 starts with it off
static void nvXeFlipHome(IOService *fb);
static int gIopXeFlip = 1;   // on by default since 032xeflip passed (19/12); boot-arg -xegfxnoflip starts with it off
static void nvXeVblSysctls(void)
{
    { int v = 0; if (PE_parse_boot_argn("xegfxflippause", &v, sizeof v)) gXeFlipPauseOn = v != 0; }
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_pause); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_pauses); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_pause_late);
    { int off = 0; if (PE_parse_boot_argn("-xegfxnoflip", &off, sizeof off)) { gIopXeFlip = 0; ALOG("iop: -xegfxnoflip: Intel panel frames are copied"); } }
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_vblsync);   sysctl_register_oid(&sysctl__debug_xeaccel_iop_copy_us);
    if (!gIopCapBuf) gIopCapBuf = (unsigned *)IOMalloc((size_t)kIopCap * kIopCap * 4);
    if (!gIopCapBuf2) gIopCapBuf2 = (unsigned *)IOMalloc((size_t)kIopCap * kIopCap * 4);
    if (!gXeClk && (gXeClk = (NVXeClk *)IOMalloc(sizeof(NVXeClk) * kXeClk))) bzero(gXeClk, sizeof(NVXeClk) * kXeClk);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_clk); sysctl_register_oid(&sysctl__debug_xeaccel_iop_clkbuf);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_clk_x); sysctl_register_oid(&sysctl__debug_xeaccel_iop_clk_y);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_clflush);   sysctl_register_oid(&sysctl__debug_xeaccel_iop_capbuf); sysctl_register_oid(&sysctl__debug_xeaccel_iop_capbuf2); sysctl_register_oid(&sysctl__debug_xeaccel_iop_cap_delay_us);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_cap_x);     sysctl_register_oid(&sysctl__debug_xeaccel_iop_cap_y);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_cap_arm);   sysctl_register_oid(&sysctl__debug_xeaccel_iop_cap_seq);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_copy_us_max); sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_wait_us);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_pipe);  sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_hit);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_miss);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_tile_ok); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_tile_copied);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_us); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_us_max); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_ok); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_slow);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_queue_waits); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_queue_timeouts); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_queue_us_max); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_stuck); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_async_lost);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_spin_us); sysctl_register_oid(&sysctl__debug_xeaccel_iop_vbl_late);
    sysctl_register_oid(&sysctl__debug_xeaccel_mmio_addr);     sysctl_register_oid(&sysctl__debug_xeaccel_mmio_win); sysctl_register_oid(&sysctl__debug_xeaccel_fb_pat); sysctl_register_oid(&sysctl__debug_xeaccel_flip_test); sysctl_register_oid(&sysctl__debug_xeaccel_flip_test_ok); sysctl_register_oid(&sysctl__debug_xeaccel_flip_test_refused); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_ok); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_fallback); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_busy); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_us); sysctl_register_oid(&sysctl__debug_xeaccel_iop_xe_flip_us_max); sysctl_register_oid(&sysctl__debug_xeaccel_colour); sysctl_register_oid(&sysctl__debug_xeaccel_colour_vid); sysctl_register_oid(&sysctl__debug_xeaccel_colour_err); sysctl_register_oid(&sysctl__debug_xeaccel_colour_dirty); sysctl_register_oid(&sysctl__debug_xeaccel_dpcd_addr); sysctl_register_oid(&sysctl__debug_xeaccel_dpcd);
}
static uint64_t nvXeUs(uint64_t t0) { uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns); return ns / 1000; }
// Waits (at most 25 ms) until the transcoder showing an h-line mode is in vblank. Read-only: TRANSCONF, TRANS_VTOTAL
// and PIPEDSL of pipes A-D on display version 12 and later; XeGfx leaves the display to the firmware's mode.
static IOLock *gXeLineLock; static unsigned gXeLineNs; static int gXeLinePipe = -1;   // time per line, measured once per pipe
static bool nvXeWaitVblank(IOPCIDevice *pci, unsigned h)
{
    if (!pci) return false;
    if (!gXeMmio) gXeMmio = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
    if (!gXeMmio || gXeMmio->getLength() < 0x80000) return false;
    volatile uint32_t *r = (volatile uint32_t *)gXeMmio->getVirtualAddress();
    int p = gIopVblPipe;
    if (p < 0 || !(r[(0x70008 + p * 0x1000) / 4] & 0x80000000u) || (r[(0x6000C + p * 0x1000) / 4] & 0xffff) + 1 != h) {
        p = -1;
        for (int i = 0; i < 4 && p < 0; i++)
            if ((r[(0x70008 + i * 0x1000) / 4] & 0x80000000u) && (r[(0x6000C + i * 0x1000) / 4] & 0xffff) + 1 == h) p = i;
        if (p != gIopVblPipe) ALOG("iop: Intel panel %u lines: copies follow pipe %c's scanline", h, p < 0 ? '?' : 'A' + p);
        gIopVblPipe = p;
        if (p < 0) return false;
    }
    volatile uint32_t *dsl = &r[(0x70000 + p * 0x1000) / 4];
    const uint64_t t0 = mach_absolute_time();
    // spinning through the last third of every frame kept a core busy about 2.7 ms per frame at 120 Hz. Sleep to a
    // deadline just before the vblank instead and spin only the rest. Time per line is measured once per pipe.
    IOLock *&lock = gXeLineLock; unsigned &lineNs = gXeLineNs; int &linePipe = gXeLinePipe;
    if (!lock) {
        IOLock *l = IOLockAlloc();
        if (l && !OSCompareAndSwapPtr(nullptr, l, &lock)) IOLockFree(l);
    }
    if (linePipe != p) {
        const unsigned l0 = *dsl & 0xfffff; const uint64_t m0 = mach_absolute_time();
        IODelay(300);
        const unsigned l1 = *dsl & 0xfffff; uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time() - m0, &ns);
        if (l1 > l0 + 4 && (l1 < h || l0 >= h)) { lineNs = (unsigned)(ns / (l1 - l0)); linePipe = p; ALOG("iop: %u ns per scanline", lineNs); }
    }
    unsigned last = 0;
    uint64_t spun = 0;
    for (;;) {
        const unsigned line = *dsl & 0xfffff;
        if (line >= h) break;
        if (line < last) { OSAddAtomic64(1, &gCntIopVblLate); break; }   // slept through the vblank: copy now, not a frame later
        last = line;
        const uint64_t us = nvXeUs(t0);
        if (us > 25000) { gIopVblWaitUs = (int)us; return false; }
        const uint64_t left = (linePipe == p) ? (uint64_t)(h - line) * lineNs / 1000 : 0;
        if (lock && left > 250) {
            // timer coalescing may fire up to 1/8 of the interval late (kern.timer_coalesce_*_scale 3), which ran past the
            // vblank on 7 % of frames: leave that much, and the next pass sleeps the short remainder
            uint64_t dl; clock_interval_to_deadline((uint32_t)((left - 120) * 7 / 8), kMicrosecondScale, &dl);
            IOLockLock(lock); IOLockSleepDeadline(lock, (void *)&spun, dl, THREAD_UNINT); IOLockUnlock(lock);
        } else if (!left && h - line > h / 3) IOSleep(1);
        else { IODelay(5); spun += 5; }
    }
    gIopVblSpinUs = (int)spun;
    gIopVblWaitUs = (int)nvXeUs(t0);
    return true;
}
// </wtl>
// The Intel panel's swap off the caller's thread. Waiting for the composite, then for the vblank, then copying, all
// inside performTransaction, held WindowServer until its own frame was on the panel: CPU and GPU took turns, and window
// animations ran near 40 frames/s at 120 Hz. The worker does those steps in the same order and then signals the pipe.
// IOAcceleratorFamily2 marks the transaction live before it calls performTransaction, handles the signal on the same
// work loop, and performs the next queued transaction only when this one is complete (event_interrupt_gated), so the
// surface is not handed back early and one frame at a time is in flight. debug.xeaccel_iop_xe_async=0 goes back to the
// copy on the caller's thread, live.
extern "C" {
void _ZN18IOAccelDisplayPipe26signalTransactionInterruptEPv(void *pipe, void *arg);
struct thread_call *thread_call_allocate(void (*func)(void *, void *), void *param0);
int thread_call_enter(struct thread_call *call);
}
static struct { NVDisplayPipe *pipe; IOService *fb; IOSurface *s; const unsigned *src; unsigned w, h, pitch, head;
                uint64_t t0; volatile SInt32 busy; struct thread_call *call; unsigned turn; } gXeSwap;
static IOLock *gXeSwapLock;
static bool nvXeSwapBusy(const void *pipe)
{
    return __atomic_load_n(&gXeSwap.busy, __ATOMIC_ACQUIRE) && gXeSwap.pipe == pipe;
}
// The worker is bounded (1 s for the GPU, 25 ms for the vblank, 8 ms for the accelerator lock); the family does not
// perform a second transaction before the first completes, so this only waits when the pipe changed under a swap.
static bool nvXeSwapIdle(void)
{
    if (!gXeSwapLock || !__atomic_load_n(&gXeSwap.busy, __ATOMIC_ACQUIRE)) return true;
    uint64_t end = 0; clock_interval_to_deadline(kXeSwapGpuWaitMs + 300, kMillisecondScale, &end);
    IOLockLock(gXeSwapLock);
    while (__atomic_load_n(&gXeSwap.busy, __ATOMIC_ACQUIRE) && mach_absolute_time() < end)
        IOLockSleepDeadline(gXeSwapLock, (event_t)&gXeSwap.busy, end, THREAD_UNINT);
    const bool idle = !__atomic_load_n(&gXeSwap.busy, __ATOMIC_ACQUIRE);
    IOLockUnlock(gXeSwapLock);
    return idle;
}
// false = the composite is still not finished after kXeSwapGpuWaitMs: the caller leaves the panel as it is
static bool nvXeSwapWaitGpu(IOSurface *s)
{
    const uint64_t t0 = mach_absolute_time();
    const bool done = nvSurfWaitReady(s->getSurfaceID(), kXeSwapGpuWaitMs);
    const uint64_t us = nvXeUs(t0);
    if (!done || us > 100000) {
        const SInt64 k = OSAddAtomic64(1, &gCntXeSwapSlow);
        if (k < 40) ALOG("iop: surface %u: composite %s after %llu ms", (unsigned)s->getSurfaceID(), done ? "ready" : "NOT ready, frame skipped,", us / 1000);
    }
    return done;
}
// Frames in X tiles (512 bytes by 8 rows, 4 KB each, no address swizzling on these GPUs). The GPU writes a composited
// pixel into them in 0.20-0.37 ns against 0.79 into rows (g15/medir/leitura.m, UHD of the i5-13450HX, 1450 MHz), the display plane reads
// them, and they fill the same pages as the rows when the pitch is a multiple of 512 and the height of 8. The plugin
// asks for it per surface (selector 7) and lays its images over the surface accordingly; the list below is what both
// sides go by. A surface enters it when a frame of it has been on the panel, and holds a reference, so its id stays its own.
#define XE_TILE_W 512u
static void nvXeTileRows(unsigned char *d, const unsigned char *s, unsigned h, unsigned pitch)
{
    for (unsigned y = 0; y < h; y++) for (unsigned t = 0; t < pitch / XE_TILE_W; t++)
        memcpy(d + (size_t)(y >> 3) * 8 * pitch + (size_t)t * 4096 + (y & 7) * XE_TILE_W, s + (size_t)y * pitch + t * XE_TILE_W, XE_TILE_W);
}
static void nvXeUntileRows(unsigned char *d, unsigned dpitch, const unsigned char *s, unsigned h, unsigned pitch,
                           unsigned visibleWidth=0)
{
    // Only the second head invokes the bounded visible-width path.
    // The existing callers keep their original byte-for-byte behavior.
    if(visibleWidth){
        XeHdmiPresent::visibleTileSpans(visibleWidth,h,pitch,dpitch,
            [d,s](uint64_t dst,uint64_t src,unsigned n){memcpy(d+dst,s+src,n);});
        return;
    }
    const unsigned row = dpitch < pitch ? dpitch : pitch;
    for (unsigned y = 0; y < h; y++) for (unsigned t = 0; t * XE_TILE_W < row; t++) {
        const unsigned at = t * XE_TILE_W, n = row - at < XE_TILE_W ? row - at : XE_TILE_W;
        memcpy(d + (size_t)y * dpitch + at, s + (size_t)(y >> 3) * 8 * pitch + (size_t)t * 4096 + (y & 7) * XE_TILE_W, n);
    }
}
static struct { IOSurface *s; unsigned id; bool x; unsigned long long use; } gXeTile[16];
static unsigned long long gXeTileTick;
static IOLock *gXeTileLock;
static int gXeTileCan = -1;            // the framebuffer kext shows X tiles (asked once, with the first frame)
static SInt64 gCntXeTileFlip, gCntXeTileCopy;
static IOLock *nvXeTileLk(void)
{
    if (!gXeTileLock) { IOLock *l = IOLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gXeTileLock)) IOLockFree(l); }
    return gXeTileLock;
}
static bool nvXeTileIs(IOSurface *s)
{
    IOLock *l = s ? nvXeTileLk() : nullptr;
    if (!l) return false;
    bool x = false;
    IOLockLock(l);
    for (unsigned i = 0; i < 16; i++) if (gXeTile[i].s == s) { x = gXeTile[i].x; break; }
    IOLockUnlock(l);
    return x;
}
// a frame of s is on the panel (swap worker)
static void nvXeTileShown(IOService *fb, IOSurface *s, unsigned h, unsigned pitch)
{
    if (gXeTileCan < 0) {
        const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgScanoutTiles");
        gXeTileCan = sym && fb->callPlatformFunction(sym, false, nullptr, nullptr, nullptr, nullptr) == kIOReturnSuccess;
        if (sym) sym->release();
    }
    IOLock *l = nvXeTileLk();
    if (gXeTileCan != 1 || !l || (pitch % XE_TILE_W) || (h & 7)) return;
    OSObject *gone[16]; unsigned ng = 0; int k = -1;
    IOLockLock(l);
    for (unsigned i = 0; i < 16; i++) if (gXeTile[i].s == s) { gXeTile[i].use = ++gXeTileTick; IOLockUnlock(l); return; }
    // only this list still holds it: its owner let it go
    for (unsigned i = 0; i < 16; i++) if (gXeTile[i].s && ((OSObject *)gXeTile[i].s)->getRetainCount() == 1) { gone[ng++] = (OSObject *)gXeTile[i].s; gXeTile[i].s = nullptr; }
    for (int i = 0; i < 16; i++) {
        if (!gXeTile[i].s) { k = i; break; }
        if (!gXeTile[i].x && (k < 0 || gXeTile[i].use < gXeTile[k].use)) k = i;   // a tiled one never leaves while it lives
    }
    if (k >= 0) {
        if (gXeTile[k].s) gone[ng++] = (OSObject *)gXeTile[k].s;
        ((OSObject *)s)->retain();
        gXeTile[k].s = s; gXeTile[k].id = (unsigned)s->getSurfaceID(); gXeTile[k].x = false; gXeTile[k].use = ++gXeTileTick;
    }
    IOLockUnlock(l);
    while (ng) gone[--ng]->release();
}
// selector 7: op 0 asks, 1 the plugin draws this surface in X tiles from now on, 2 in rows again (WindowServer, after
// nvXePanelWait: no frame of it is queued). Answers 0 not a panel surface, 1 one in rows, 2 one in X tiles.
static unsigned nvXeTileCtl(unsigned id, unsigned op)
{
    IOLock *l = id ? nvXeTileLk() : nullptr;
    if (!l) return 0;
    unsigned st = 0; bool turned = false;
    IOLockLock(l);
    for (unsigned i = 0; i < 16; i++) if (gXeTile[i].s && gXeTile[i].id == id) {
        if (op) { turned = gXeTile[i].x != (op == 1); gXeTile[i].x = op == 1; }
        st = gXeTile[i].x ? 2 : 1; break;
    }
    IOLockUnlock(l);
    if (turned) { static SInt32 n; if (OSIncrementAtomic(&n) < 24) ALOG("iop: panel surface %u drawn in %s", id, st == 2 ? "X tiles" : "rows"); }
    return st;
}
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_tile_ok, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeTileFlip, "Intel panel frames shown in X tiles");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_tile_copied, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&gCntXeTileCopy, "X-tiled panel frames put back in rows and copied instead");
static bool nvXeSwapCopy(void)
{
    const unsigned w = gXeSwap.w, h = gXeSwap.h, pitch = gXeSwap.pitch, head = gXeSwap.head;
    const unsigned *src = gXeSwap.src;
    NVAccel *a = NVAccel::gAccel;
    // A composite queued behind an app's long GPU work takes more than 100 ms without any hang. Copied then, the surface
    // still held what WindowServer drew in it a few frames ago, and the panel went back in time (an animation stepping
    // back, the login progress bar dropping from 100 %). This thread holds nobody else up, so it waits longer, and a
    // frame that still is not ready leaves the picture that is on the panel.
    if (!nvXeSwapWaitGpu(gXeSwap.s)) return false;
    if (!a || !nvAccelSurfCopyReady(gXeSwap.s, head)) return false;
    struct NVRMVramRequest q;
    for (unsigned i = 0; i < sizeof q; i++) ((volatile unsigned char *)&q)[i] = 0;
    q.version = NVRM_VRAM_ABI_VERSION;
    const IOReturn ret = a->askFramebufferForScanout(&q, gXeSwap.fb);
    if (ret != kIOReturnSuccess || !q.kva || q.pitch < 4 || w != q.width || h != q.height) {
        NVIOPLOG("worker: scanout 0x%x kva %p %ux%u pitch %u for a %ux%u frame", (unsigned)ret, q.kva, q.width, q.height, q.pitch, w, h);
        return false;
    }
    OSAddAtomic64(1, nvXeWaitVblank(a->fPCI, a->fPanelLines ? a->fPanelLines : h) ? &gCntIopVblHit : &gCntIopVblMiss);
    const uint64_t t0 = mach_absolute_time();
    unsigned char *d = (unsigned char *)q.kva;
    NVXeClk *clk = nvXeClkBefore((const volatile unsigned *)d, q.pitch / 4, src, pitch / 4, w, h, (unsigned)gXeSwap.s->getSurfaceID());
    if (nvXeTileIs(gXeSwap.s)) { nvXeUntileRows(d, q.pitch, (const unsigned char *)src, h, pitch); OSAddAtomic64(1, &gCntXeTileCopy); }
    else if (pitch == q.pitch) memcpy(d, src, (size_t)h * pitch);
    else {
        const size_t row = ((pitch < q.pitch) ? pitch : q.pitch) & ~3u;
        for (unsigned y = 0; y < h; y++) memcpy(d + (size_t)y * q.pitch, (const unsigned char *)src + (size_t)y * pitch, row);
    }
    nvXeClkAfter(clk, src, pitch / 4, w, h);
    gIopCopyUs = (int)nvXeUs(t0);
    if (gIopCopyUs > gIopCopyUsMax) gIopCopyUsMax = gIopCopyUs;
    return true;
}
// Scan-out without the CPU copy, step 1: a bench test. Writing 1-4 to debug.xeaccel_flip_test arms it with PAT index
// N-1 (add 8 to flush the frame from the CPU cache first). The next frame the worker copies is also mapped in the GGTT
// over its own pages (XeGfxResident "xgScanoutMap") and plane 1 is pointed at it (XeGfxIntelFB "xgScanoutFlip") for
// 5 s, then back to the GOP's surface, unmapped and released. The copy goes on underneath, so nothing else changes;
// any refusal is only logged. WindowServer keeps drawing into its surfaces, so the picture may move in steps.
extern "C" boolean_t thread_call_enter_delayed(struct thread_call *call, uint64_t deadline);
static int gXeFlipTest;            // armed value, 0 when idle
static volatile SInt32 gXeFlipTestState;   // 0 idle, 1 armed, 2 showing
static SInt64 gCntFlipTestOk, gCntFlipTestRefused;
static struct { IOSurface *s; IOMemoryDescriptor *md; IOService *fb; uint64_t off; unsigned id; struct thread_call *back; } gXeFlipT;
static IOReturn nvXeFlipCall(IOService *fb, uint64_t off, unsigned pitch, bool x = false)
{
    const OSSymbol *sym = OSSymbol::withCStringNoCopy(x ? "xgScanoutFlipX" : "xgScanoutFlip");
    const IOReturn r = sym ? fb->callPlatformFunction(sym, false, (void *)(uintptr_t)off, (void *)(uintptr_t)pitch, nullptr, nullptr) : kIOReturnNoMemory;
    if (sym) sym->release();
    return r;
}
static int nvXeScanoutUnmap(uint64_t off)
{
    IOService *res = nvXeResident(); int err = ENXIO;
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgScanoutUnmap");
    if (res && sym && res->callPlatformFunction(sym, false, (void *)(uintptr_t)off, nullptr, nullptr, &err) != kIOReturnSuccess) err = EIO;
    if (sym) sym->release();
    return err;
}
static void nvXeFlipTestEnd(const char *why)
{
    const IOReturn r = nvXeFlipCall(gXeFlipT.fb, 0, 0);
    const int u = nvXeScanoutUnmap(gXeFlipT.off);
    ALOG("flip test: surface %u %s; back to the GOP surface 0x%x, GGTT 0x%llx unmapped %d", gXeFlipT.id, why, (unsigned)r,
         (unsigned long long)gXeFlipT.off, u);
    gXeFlipT.md->complete(); gXeFlipT.md->release(); ((OSObject *)gXeFlipT.s)->release(); gXeFlipT.fb->release();
    gXeFlipT.s = nullptr; gXeFlipT.md = nullptr; gXeFlipT.fb = nullptr;
    gXeFlipTest = 0;
    __atomic_store_n(&gXeFlipTestState, 0, __ATOMIC_RELEASE);
}
static void nvXeFlipTestBack(void *, void *) { nvXeFlipTestEnd("shown 5 s"); }
static void nvXeFlipTestTry(IOService *fb, IOSurface *s, const void *src, unsigned w, unsigned h, unsigned pitch)
{
    if (!OSCompareAndSwap(1, 2, &gXeFlipTestState)) return;
    const bool flush = gXeFlipTest & 8, x = gXeFlipTest & 16;
    const unsigned pat = x ? 0xffu : (unsigned)((gXeFlipTest & 7) - 1);
    IOBufferMemoryDescriptor *own = nullptr;   // +16: a copy of the frame in X tiles, in memory of our own
    const unsigned id = (unsigned)s->getSurfaceID();
    const char *why = nullptr;
    IOMemoryDescriptor *md = s->getMemoryDescriptor();
    const unsigned n = (unsigned)(((uint64_t)h * pitch + 4095) >> 12);
    unsigned long long *pg = nullptr;
    if (!gXeFlipT.back) gXeFlipT.back = thread_call_allocate(nvXeFlipTestBack, nullptr);
    if (x && s->getPixelFormat() == 0x42475241u && !(pitch % XE_TILE_W) && !(h & 7) && !nvXeTileIs(s)) {
        own = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut | kIOMapWriteCombineCache, (mach_vm_size_t)h * pitch, 0x7ffffff000ull);
        if (own) { nvXeTileRows((unsigned char *)own->getBytesNoCopy(), (const unsigned char *)src, h, pitch); __asm__ __volatile__("sfence" ::: "memory"); }
        md = own;
    }
    if (s->getPixelFormat() != 0x42475241u) why = "is not BGRA";
    else if (x && !own) why = "cannot be copied into X tiles (pitch not a multiple of 512, height not of 8, tiled already, or no memory)";
    else if (pitch & 63) why = "has a row pitch that is not a multiple of 64";
    else if (!md || (uint64_t)h * pitch > md->getLength()) why = "has no memory descriptor that large";
    else if (!gXeFlipT.back || !(pg = (unsigned long long *)IOMalloc((size_t)n * 8))) why = "found no memory for the test";
    else if (md->prepare() != kIOReturnSuccess) why = "would not prepare";
    if (why) {
        OSAddAtomic64(1, &gCntFlipTestRefused);
        ALOG("flip test: surface %u %ux%u pitch %u %s; nothing changed", id, w, h, pitch, why);
        if (pg) IOFree(pg, (size_t)n * 8);
        if (own) own->release();
        gXeFlipTest = 0; __atomic_store_n(&gXeFlipTestState, 0, __ATOMIC_RELEASE);
        return;
    }
    for (unsigned i = 0; i < n && !why; i++) {
        IOByteCount len = 0;
        pg[i] = md->getPhysicalSegment((IOByteCount)i << 12, &len, kIOMemoryMapperNone);
        if (!pg[i] || (pg[i] & 0xfff)) why = "has a page that is not page aligned";
    }
    struct { unsigned long long off; int err; } m = { 0, ENXIO };
    if (!why) {
        if (flush && !x) nvXeIopClflush(src, (size_t)h * pitch);
        IOService *res = nvXeResident();
        const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgScanoutMap");
        if (!res || !sym || res->callPlatformFunction(sym, false, pg, (void *)(uintptr_t)n, (void *)(uintptr_t)pat, &m) != kIOReturnSuccess) m.err = ENXIO;
        if (sym) sym->release();
        if (m.err) why = "could not be mapped in the GGTT";
    }
    IOFree(pg, (size_t)n * 8);
    if (why) {
        OSAddAtomic64(1, &gCntFlipTestRefused);
        ALOG("flip test: surface %u %ux%u pitch %u %s (%d); nothing changed", id, w, h, pitch, why, m.err);
        md->complete(); if (own) own->release();
        gXeFlipTest = 0; __atomic_store_n(&gXeFlipTestState, 0, __ATOMIC_RELEASE);
        return;
    }
    if (!own) md->retain();
    ((OSObject *)s)->retain(); fb->retain();
    gXeFlipT.s = s; gXeFlipT.md = md; gXeFlipT.fb = fb; gXeFlipT.off = m.off; gXeFlipT.id = id;
    const IOReturn r = nvXeFlipCall(fb, m.off, pitch, x);
    ALOG("flip test: surface %u %ux%u pitch %u, %u pages at GGTT 0x%llx PAT %u%s: flip 0x%x", id, w, h, pitch, n,
         m.off, pat, x ? " in X tiles" : flush ? " flushed" : "", (unsigned)r);
    if (r != kIOReturnSuccess) { OSAddAtomic64(1, &gCntFlipTestRefused); nvXeFlipTestEnd("refused by the framebuffer"); return; }
    OSAddAtomic64(1, &gCntFlipTestOk);
    uint64_t dl; clock_interval_to_deadline(5, kSecondScale, &dl);
    thread_call_enter_delayed(gXeFlipT.back, dl);
}
static int xeaccel_flip_test_sysctl SYSCTL_HANDLER_ARGS
{
    int v = gXeFlipTest;
    int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || !req->newptr) return err;
    if ((v & ~24) < 1 || (v & ~24) > 4) return EINVAL;
    if (gIopXeFlip) return EBUSY;   // the per-frame flip owns the plane
    if (!OSCompareAndSwap(0, 1, &gXeFlipTestState)) return EBUSY;
    gXeFlipTest = v;
    ALOG("flip test armed: PAT %d%s on the next Intel panel frame", (v & 7) - 1, (v & 8) ? ", flushed" : "");
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_flip_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, 0, 0, xeaccel_flip_test_sysctl, "I",
            "1-4: show the next Intel panel frame from its own pages for 5 s with PAT index N-1 (+8: flush it first, +16: a copy of it in X tiles)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_flip_test_ok, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntFlipTestOk, "flip tests shown");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_flip_test_refused, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntFlipTestRefused, "flip tests refused (see the log)");
// Scan-out without the CPU copy, step 2: debug.xeaccel_iop_xe_flip=1 (the default) shows each composited frame from its own pages
// instead of copying it. A BGRA surface the size of the mode, with a row pitch that is a multiple of 64, is prepared
// (wired), mapped once in the GGTT with I915_CACHE_NONE (XeGfxResident "xgScanoutMap") and kept in a cache of 8,
// like nvAccelIopFlip's on NVIDIA. Per frame, after the GPU wait, plane 1 is armed at it (XeGfxIntelFB
// "xgScanoutFlip", no wait), the worker sleeps to the vblank and then waits for PLANE_SURFLIVE ("xgScanoutLive").
// The frame on the panel and the one before stay mapped and retained; an entry leaving the cache is unmapped and
// released. Any refusal (format, pitch, size, map, a flip still landing, a mode change or display sleep) copies that
// frame, after the plane is back on the GOP's surface; so does the key set back to 0, which also empties the cache.
// Only the swap worker touches this state, and performTransaction only once the worker is idle.
static SInt64 gCntXeFlipOk, gCntXeFlipFallback, gCntXeFlipBusy;
static int gXeFlipUs, gXeFlipUsMax;
struct NVXeFlipEnt { IOSurface *s; IOMemoryDescriptor *md; uint64_t off; unsigned pitch, h; unsigned long long use; };
static NVXeFlipEnt gXeFlipC[8];
static int gXeFlipFront = -1, gXeFlipPrev = -1;
static bool gXeFlipOnPlane;            // the plane was last armed at one of ours
static unsigned long long gXeFlipTick;
static unsigned gXeFlipLogs;
#define nvXeFlipLog(...) do { if (gXeFlipLogs < 32) { gXeFlipLogs++; ALOG(__VA_ARGS__); } } while (0)
static IOReturn nvXeFlipArm(IOService *fb, uint64_t off, unsigned pitch, bool x)
{
    const OSSymbol *sym = OSSymbol::withCStringNoCopy(x ? "xgScanoutFlipX" : "xgScanoutFlip");
    const IOReturn r = sym ? fb->callPlatformFunction(sym, false, (void *)(uintptr_t)off, (void *)(uintptr_t)pitch, (void *)1, nullptr) : kIOReturnNoMemory;
    if (sym) sym->release();
    return r;
}
static bool nvXeFlipLive(IOService *fb)
{
    uint32_t live = 0;
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgScanoutLive");
    if (!sym || fb->callPlatformFunction(sym, false, &live, nullptr, nullptr, nullptr) != kIOReturnSuccess) live = 0;
    if (sym) sym->release();
    return live != 0;
}
static void nvXeFlipDrop(int i)
{
    NVXeFlipEnt *e = &gXeFlipC[i];
    if (!e->s) return;
    const int u = nvXeScanoutUnmap(e->off);
    if (u) nvXeFlipLog("iop: xe flip: GGTT 0x%llx of surface %u unmapped with %d", (unsigned long long)e->off, (unsigned)e->s->getSurfaceID(), u);
    e->md->complete(); e->md->release(); ((OSObject *)e->s)->release();
    e->s = nullptr; e->md = nullptr; e->off = 0;
    if (gXeFlipFront == i) gXeFlipFront = -1;
    if (gXeFlipPrev == i) gXeFlipPrev = -1;
}
// The plane back on the GOP's surface (waiting for it), before a copy. With the key at 0 the cache is emptied too.
static void nvXeFlipHome(IOService *fb)
{
    if (gXeFlipOnPlane && fb) {
        const IOReturn r = nvXeFlipCall(fb, 0, 0);
        if (r != kIOReturnSuccess) nvXeFlipLog("iop: xe flip: way back to the GOP surface answered 0x%x", (unsigned)r);
        gXeFlipOnPlane = false;
        gXeFlipFront = gXeFlipPrev = -1;   // the plane reads none of ours now (a timeout above is the plane's own hang)
    }
    if (!gIopXeFlip && !gXeFlipOnPlane) for (int i = 0; i < 8; i++) nvXeFlipDrop(i);
}
// The cache entry for s, mapped; -1 (logged) when it cannot be one.
static int nvXeFlipEntry(IOSurface *s, unsigned h, unsigned pitch)
{
    int k = -1;
    for (int i = 0; i < 8; i++) if (gXeFlipC[i].s == s) {
        if (gXeFlipC[i].pitch == pitch && gXeFlipC[i].h == h) { gXeFlipC[i].use = ++gXeFlipTick; return i; }
        if (i == gXeFlipFront || i == gXeFlipPrev) return -1;   // reshaped while on the panel: copy until it leaves
        nvXeFlipDrop(i); k = i; break;
    }
    if (k < 0) for (int i = 0; i < 8; i++) {
        if (i == gXeFlipFront || i == gXeFlipPrev) continue;
        if (!gXeFlipC[i].s) { k = i; break; }
        if (k < 0 || gXeFlipC[i].use < gXeFlipC[k].use) k = i;
    }
    if (k < 0) return -1;
    nvXeFlipDrop(k);
    const unsigned id = (unsigned)s->getSurfaceID();
    IOMemoryDescriptor *md = s->getMemoryDescriptor();
    const unsigned n = (unsigned)(((uint64_t)h * pitch + 4095) >> 12);
    if (!md || (uint64_t)h * pitch > md->getLength()) { nvXeFlipLog("iop: xe flip: surface %u %u lines pitch %u has no memory that large", id, h, pitch); return -1; }
    unsigned long long *pg = (unsigned long long *)IOMalloc((size_t)n * 8);
    if (!pg) return -1;
    if (md->prepare() != kIOReturnSuccess) { IOFree(pg, (size_t)n * 8); nvXeFlipLog("iop: xe flip: surface %u would not prepare", id); return -1; }
    bool ok = true;
    for (unsigned i = 0; i < n && ok; i++) {
        IOByteCount len = 0;
        pg[i] = md->getPhysicalSegment((IOByteCount)i << 12, &len, kIOMemoryMapperNone);
        ok = pg[i] && !(pg[i] & 0xfff);
    }
    struct { unsigned long long off; int err; } m = { 0, ENXIO };
    if (ok) {
        IOService *res = nvXeResident();
        const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgScanoutMap");
        if (!res || !sym || res->callPlatformFunction(sym, false, pg, (void *)(uintptr_t)n, (void *)(uintptr_t)0xff, &m) != kIOReturnSuccess) m.err = ENXIO;
        if (sym) sym->release();
    }
    IOFree(pg, (size_t)n * 8);
    if (!ok || m.err) {
        md->complete();
        nvXeFlipLog("iop: xe flip: surface %u (%u pages) %s (%d)", id, n, ok ? "could not be mapped in the GGTT" : "has a page that is not page aligned", m.err);
        return -1;
    }
    md->retain(); ((OSObject *)s)->retain();
    NVXeFlipEnt *e = &gXeFlipC[k];
    e->s = s; e->md = md; e->off = m.off; e->pitch = pitch; e->h = h; e->use = ++gXeFlipTick;
    nvXeFlipLog("iop: xe flip: surface %u pitch %u, %u pages at GGTT 0x%llx", id, pitch, n, m.off);
    return k;
}
// debug.xeaccel_iop_xe_flip_pause / boot-arg xegfxflippause: a flip armed in the vblank sleeps to the next one in one go (xe_flippause.h)
static SInt64 gCntXeFlipPause, gCntXeFlipPauseLate;
#include "xe_flippause.h"
struct NVXeFlipPauseHw {
    volatile uint32_t *dsl; IOService *fb;
    unsigned line() { return *dsl & 0xfffff; }
    bool live() { return nvXeFlipLive(fb); }
    void delay(unsigned us) { IODelay(us); }
    void sleep(uint32_t us)
    {
        uint64_t dl; clock_interval_to_deadline(us, kMicrosecondScale, &dl);
        IOLockLock(gXeLineLock); IOLockSleepDeadline(gXeLineLock, (void *)this, dl, THREAD_UNINT); IOLockUnlock(gXeLineLock);
    }
};
static bool nvXeFlipPause(IOService *fb, unsigned h)
{
    const int p = gIopVblPipe;
    if (!gXeFlipPauseOn || p < 0 || !gXeMmio || !gXeLineLock || gXeLinePipe != p) return false;   // nvXeWaitVblank finds them out
    volatile uint32_t *r = (volatile uint32_t *)gXeMmio->getVirtualAddress();
    const uint32_t vt = r[(0x6000C + p * 0x1000) / 4];
    if ((vt & 0xffff) + 1 != h) return false;
    NVXeFlipPauseHw hw = { &r[(0x70000 + p * 0x1000) / 4], fb };
    unsigned slept, late;
    const bool live = xe_flippause(hw, h, (vt >> 16) + 1, gXeLineNs, slept, late);
    if (slept) OSAddAtomic64(1, &gCntXeFlipPause);
    if (late) OSAddAtomic64(1, &gCntXeFlipPauseLate);
    return live;
}
// 0: on the panel; 1: not shown (the composite never finished, the panel keeps its picture); 2: copy it
static int nvXeFlipFrame(void)
{
    IOSurface *s = gXeSwap.s; IOService *fb = gXeSwap.fb;
    const unsigned w = gXeSwap.w, h = gXeSwap.h, pitch = gXeSwap.pitch;
    NVAccel *a = NVAccel::gAccel;
    if (!gIopXeFlip || __atomic_load_n(&gXeFlipTestState, __ATOMIC_ACQUIRE) || !a) return 2;
    if (s->getPixelFormat() != 0x42475241u || (pitch & 63)) { OSAddAtomic64(1, &gCntXeFlipFallback); return 2; }
    struct NVRMVramRequest q;
    for (unsigned i = 0; i < sizeof q; i++) ((volatile unsigned char *)&q)[i] = 0;
    q.version = NVRM_VRAM_ABI_VERSION;
    if (a->askFramebufferForScanout(&q, fb) != kIOReturnSuccess || w != q.width || h != q.height) { OSAddAtomic64(1, &gCntXeFlipFallback); return 2; }
    if (!nvXeSwapWaitGpu(s)) return 1;
    if (!nvAccelSurfCopyReady(s, gXeSwap.head)) return 1;
    const int k = nvXeFlipEntry(s, h, pitch);
    if (k < 0) { OSAddAtomic64(1, &gCntXeFlipFallback); return 2; }
    const uint64_t t0 = mach_absolute_time();
    const bool x = nvXeTileIs(s);
    const IOReturn r = nvXeFlipArm(fb, gXeFlipC[k].off, pitch, x);
    if (r == kIOReturnBusy) { OSAddAtomic64(1, &gCntXeFlipBusy); OSAddAtomic64(1, &gCntXeFlipFallback); return 2; }
    if (r != kIOReturnSuccess) {
        OSAddAtomic64(1, &gCntXeFlipFallback);
        if (r != kIOReturnNotReady) nvXeFlipLog("iop: xe flip: surface %u refused by the framebuffer (0x%x)", (unsigned)s->getSurfaceID(), (unsigned)r);
        return 2;
    }
    gXeFlipOnPlane = true;
    if (x) OSAddAtomic64(1, &gCntXeTileFlip); else nvXeTileShown(fb, s, h, pitch);
    if (gXeFlipFront != k) { gXeFlipPrev = gXeFlipFront; gXeFlipFront = k; }
    // the SURF write latches at the next vblank: sleep to it, then poll the live address briefly, then by the ms
    const unsigned lines = a->fPanelLines ? a->fPanelLines : h;
    bool live = nvXeFlipPause(fb, lines);
    OSAddAtomic64(1, live || nvXeWaitVblank(a->fPCI, lines) ? &gCntIopVblHit : &gCntIopVblMiss);
    for (unsigned i = 0; !live && i < 100 && !(live = nvXeFlipLive(fb)); i++) IODelay(20);
    for (unsigned i = 0; i < 50 && !live; i++) { IOSleep(1); live = nvXeFlipLive(fb); }
    gXeFlipUs = (int)nvXeUs(t0);
    if (gXeFlipUs > gXeFlipUsMax) gXeFlipUsMax = gXeFlipUs;
    // not live after 50 ms: still armed, so this frame lands later; the next one finds the plane busy and copies
    if (!live) { OSAddAtomic64(1, &gCntXeFlipBusy); nvXeFlipLog("iop: xe flip: surface %u not live after %d us", (unsigned)s->getSurfaceID(), gXeFlipUs); }
    else gXeFlipPrev = -1;   // the frame before is no longer read by the plane
    const SInt64 n = OSAddAtomic64(1, &gCntXeFlipOk);
    if (n < 3 || n == 600) ALOG("iop: xe flip #%lld: surface %u on the panel in %d us%s", (long long)n + 1, (unsigned)s->getSurfaceID(), gXeFlipUs, live ? "" : " (not live yet)");
    return 0;
}
static int xeaccel_iop_xe_flip_sysctl SYSCTL_HANDLER_ARGS
{
    int v = gIopXeFlip;
    int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || !req->newptr) return err;
    if (v != 0 && v != 1) return EINVAL;
    if (v && __atomic_load_n(&gXeFlipTestState, __ATOMIC_ACQUIRE)) return EBUSY;
    gIopXeFlip = v;
    ALOG("iop: debug.xeaccel_iop_xe_flip=%d (%s)", v, v ? "Intel panel frames scanned out of their own pages" : "copied again from the next frame");
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_iop_xe_flip, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, 0, 0, xeaccel_iop_xe_flip_sysctl, "I",
            "1 (default) = Intel panel frames are scanned out of their own pages (no CPU copy), 0 = copied (boot-arg -xegfxnoflip)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_flip_ok, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntXeFlipOk, "Intel panel frames shown from their own pages");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_flip_fallback, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntXeFlipFallback, "Intel panel frames copied instead (see the log)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_flip_busy, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntXeFlipBusy, "flips not live after 50 ms, or found still landing");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_flip_us, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeFlipUs, 0, "last flip, arm to PLANE_SURFLIVE, us");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_flip_us_max, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeFlipUsMax, 0, "longest flip, us (write 0 to reset)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_xe_flip_pause, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeFlipPauseOn, 0, "1 (default) = a flip armed in the vblank sleeps to the next one in one go, 0 = polled (boot-arg xegfxflippause=0)");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_flip_pauses, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntXeFlipPause, "flips that slept through the rest of a vblank");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_iop_xe_flip_pause_late, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gCntXeFlipPauseLate, "of those, how many woke with the frame already on the panel");
// Colour the display pipe is asked to apply (it is only asked when XeGfxAGDC announces the stages: xegfxagdc_colour).
// Dirty bits: 0x20 linearization, 0x40 matrix, 0x80 gamma, 0x200 and 0x400 the same two tables in a newer form that is
// counted, not applied. Runs on the pipe's work loop, before the frame of the same transaction.
#include "../../XeGfxIntelFB/xefb_colour.h"
static int gXeColVid = 0, gXeColErr = 0; static SInt64 gCntXeCol; static unsigned gXeColDirty;
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_colour, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntXeCol, "transactions that changed the pipe's colour stages");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_colour_vid, CTLFLAG_RD | CTLFLAG_LOCKED, &gXeColVid, 0, "colour tables that came in the form not applied");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_colour_err, CTLFLAG_RD | CTLFLAG_LOCKED, &gXeColErr, 0, "last error setting the colour stages");
SYSCTL_UINT(_debug, OID_AUTO, xeaccel_colour_dirty, CTLFLAG_RD | CTLFLAG_LOCKED, &gXeColDirty, 0, "colour bits seen in transactions so far");
static unsigned nvXeColTable(const IOAccelDisplayPipeGammaTable2 *t, uint32_t (*to)[3])
{
    const unsigned n = t ? t->getTableCount() : 0;
    if (n < 2 || n > XEFB_LUT_MAX) return 0;
    for (unsigned i = 0; i < n; i++) t->getTableEntry(i, (float *)&to[i][0], (float *)&to[i][1], (float *)&to[i][2]);
    return n;
}
static void nvXeColour(IOService *fb, const IOAccelDisplayPipeTransaction2 *txn)
{
    const unsigned d = (unsigned)txn->getTransactionDirtyBits() & 0x6e0u;
    if (!d) return;
    static xefb_colour *c;      // kept: the pipe's work loop serialises this
    static const OSSymbol *fn;
    OSAddAtomic64(1, &gCntXeCol); gXeColDirty |= d;
    if (d & 0x600) { gXeColVid++; if (gXeColVid <= 4) ALOG("iop: colour table in the newer form (bits %#x), not applied", d); }
    if (!(d & 0xe0)) return;
    if (!c) c = (xefb_colour *)IOMalloc(sizeof *c);
    if (!fn) fn = OSSymbol::withCStringNoCopy("xgPipeColour");
    if (!c || !fn) { gXeColErr = (int)kIOReturnNoMemory; return; }
    c->flags = 0;
    if ((c->preN = nvXeColTable(txn->getPipePreGammaTable(), c->pre))) c->flags |= XEFB_COL_PRE;
    if ((c->postN = nvXeColTable(txn->getPipePostGammaTable(), c->post))) c->flags |= XEFB_COL_POST;
    const IOAccelDisplayPipeColorMatrix m = txn->getPipeColorMatrix();
    bool any = false; for (unsigned i = 0; i < 12; i++) { c->m[i] = m.m[i]; any |= (m.m[i] & 0x7fffffffu) != 0; }
    if (any && !xefb_csc_identity(c->m)) c->flags |= XEFB_COL_CSC;      // all zero: never set
    const IOReturn r = fb->callPlatformFunction(fn, false, c, nullptr, nullptr, nullptr);
    if (r != kIOReturnSuccess) gXeColErr = (int)r;
    static int logs;
    if (logs < 12) { logs++; ALOG("iop: colour bits %#x: linearization %u, gamma %u (first %08x last %08x), matrix %08x %08x %08x / %08x %08x %08x / %08x %08x %08x + %08x %08x %08x -> 0x%x", d,
        c->preN, c->postN, c->postN ? c->post[0][1] : 0, c->postN ? c->post[c->postN - 1][1] : 0, c->m[0], c->m[1], c->m[2], c->m[4], c->m[5], c->m[6], c->m[8], c->m[9], c->m[10], c->m[3], c->m[7], c->m[11], (unsigned)r); }
}
static void nvXeSwapRun(void *, void *)
{
    NVDisplayPipe *pipe = gXeSwap.pipe; IOService *fb = gXeSwap.fb; IOSurface *s = gXeSwap.s;
    const int fl = nvXeFlipFrame();
    bool shown = fl == 0;
    if (fl == 2) { nvXeFlipHome(fb); shown = nvXeSwapCopy(); }
    if (shown) {
        if (fl == 2 && __atomic_load_n(&gXeFlipTestState, __ATOMIC_ACQUIRE) == 1) nvXeFlipTestTry(fb, s, gXeSwap.src, gXeSwap.w, gXeSwap.h, gXeSwap.pitch);
        OSAddAtomic64(1, &gCntIopSrcSurf); OSAddAtomic64(1, &gCntIopOk); OSAddAtomic64(1, &gCntIopOkHead[gXeSwap.head]);
        OSAddAtomic64(1, &gCntXeSwap);
    } else OSAddAtomic64(1, &gCntXeSwapLost);
    gXeSwapUs = (int)nvXeUs(gXeSwap.t0);
    if (gXeSwapUs > gXeSwapUsMax) gXeSwapUsMax = gXeSwapUs;
    nvXePanelDone(gXeSwap.turn);   // the surface is free again
    // Not busy before the signal: the family asks isTransactionComplete while it handles it.
    IOLockLock(gXeSwapLock);
    __atomic_store_n(&gXeSwap.busy, 0, __ATOMIC_RELEASE);
    IOLockWakeup(gXeSwapLock, (event_t)&gXeSwap.busy, false);
    IOLockUnlock(gXeSwapLock);
    _ZN18IOAccelDisplayPipe26signalTransactionInterruptEPv(pipe, nullptr);
    ((OSObject *)s)->release(); fb->release(); pipe->release();
}
// src is the pipe's cached mapping (iopMapSurface): it stays while the pipe is retained and no other frame is mapped,
// and performTransaction waits for the worker before it maps one.
static bool nvXeSwapStart(NVDisplayPipe *pipe, IOService *fb, unsigned head, IOSurface *s, const void *src, unsigned w, unsigned h, unsigned pitch, unsigned turn)
{
    if (!gXeSwapLock) gXeSwapLock = IOLockAlloc();   // the pipe's work loop serialises performTransaction
    if (!gXeSwap.call) gXeSwap.call = thread_call_allocate(nvXeSwapRun, nullptr);
    if (!gXeSwapLock || !gXeSwap.call) return false;
    pipe->retain(); fb->retain(); ((OSObject *)s)->retain();
    gXeSwap.pipe = pipe; gXeSwap.fb = fb; gXeSwap.s = s; gXeSwap.src = (const unsigned *)src;
    gXeSwap.w = w; gXeSwap.h = h; gXeSwap.pitch = pitch; gXeSwap.head = head; gXeSwap.turn = turn; gXeSwap.t0 = mach_absolute_time();
    __atomic_store_n(&gXeSwap.busy, 1, __ATOMIC_RELEASE);
    thread_call_enter(gXeSwap.call);
    return true;
}
#endif
IOReturn NVDisplayPipe::performTransaction(IOAccelDisplayPipeTransaction2 *txn)
{
    NVPIPE_CNT(gCntPipePerform);
#ifdef NMX_XEGFX
    if(auto *a=NVAccel::gAccel)if(a->isHdmiPipe(this))OSIncrementAtomic64(&gHdmiR2Perform);
    // every way out of here ends this frame's turn, but the worker's, which ends it when its copy is done
    struct Turn { unsigned seq; ~Turn() { nvXePanelDone(seq); } } turn = { nvXePanelTurn(this, txn) };
#endif
    if (!gNvIop) return (IOReturn)0xe00002c7;
    if (!txn) NVIOP_FAIL(kIOReturnBadArgument, "performTransaction(NULL)");
    NVAccel *a = NVAccel::gAccel;
    unsigned head = 0;
    IOService *fb = a ? a->pipeFramebuffer(this, &head) : nullptr;
    if (!fb) NVIOP_FAIL(kIOReturnNotAttached, "no accelerator, or pipe %p drives a framebuffer that is none of ours", this);

#ifdef NMX_XEGFX
    if (head == 4) nvXeColour(fb, txn);
    if(head==3){
        NVRMVramRequest probe{};probe.version=NVRM_VRAM_ABI_VERSION;
        const auto result=a->askFramebufferForScanout(&probe,fb);
        if(XeHdmiDrain::drop(head,result==kIOReturnOffline)){
            OSIncrementAtomic64(&gHdmiOfflineDrops);return kIOReturnSuccess;
        }
        if(result!=kIOReturnSuccess||!a->hdmiTarget(probe))return kIOReturnNotReady;
    }
#endif
    IOSurface *s  = txn->getPlaneIOSurface(0, 0);
    OSObject  *ro = txn->getPlaneResource(0, 0);
    if (!s && !ro) { OSAddAtomic64(1, &gCntIopEmpty); return kIOReturnSuccess; }
    // I-120: only plane 0 is copied to the panel; a transaction that also carries planes 1-2 (a video or other layer
    // WindowServer hands to a hardware plane) would lose them. Counted, and the first ones described. The family keeps
    // three planes (a 0x168-byte kalloc_type of 0x70-byte planes on 26.7.3) and its getters do not check the index.
    for (unsigned pl = 1; pl < 3; pl++) {
        IOSurface *ps = txn->getPlaneIOSurface(pl, 0); OSObject *pr = txn->getPlaneResource(pl, 0);
        if (!ps && !pr) continue;
#ifdef NMX_XEGFX
        if(head==3)NVIOP_FAIL(kIOReturnUnsupported,"HDMI copy path accepts only plane 0");
#endif
        const SInt64 k = OSAddAtomic64(1, &gCntIopMultiPlane);
        if (k < 24) ALOG("iop: transaction %#llx plane %u carries %s %u %llux%llu fmt %#x (plane opts %#llx, plane 0 surface %u)",
                         txn->getTransactionOptions(), pl, ps ? "surface" : "resource", ps ? ps->getSurfaceID() : 0u,
                         ps ? ps->getWidth() : 0ull, ps ? ps->getHeight() : 0ull, ps ? ps->getPixelFormat() : 0u,
                         txn->getPlaneTransactionOptions(pl), s ? s->getSurfaceID() : 0u);
    }

#ifdef NMX_XEGFX
    if (head == 4 && !nvXeSwapIdle()) {
        OSAddAtomic64(1, &gCntXeSwapStuck);
        NVIOP_FAIL(kIOReturnBusy, "the swap worker still holds the last frame");
    }
    // the crop and cache-flush probes keep the copy on this thread
    const bool worker = head == 4 && s && gXeSwapAsync && gIopVblSync && !gIopCapArm && !gIopClflush;
#else
    const bool worker = false;
#endif
    const volatile unsigned int *src = nullptr; unsigned w = 0, h = 0, pitch = 0; bool fromRes = false;
#ifdef NMX_XEGFX
    uint64_t hdmiSrcBytes=0;
#endif
    NVResource *res = OSDynamicCast(NVResource, ro);
    NVVidMemory *vm = res ? nvres_vidmem(res) : nullptr;
    static SInt32 gIopK6Logs;
    if (gIopK6Logs < 6) {
        OSIncrementAtomic(&gIopK6Logs);
        const unsigned char *kr = (const unsigned char *)res;
        ALOG("iop: K6 plane 0: surface %s id 0x%x %ux%u row %u fmt 0x%08x | resource %s w %u h %u +0xb8 %u +0xc0 %u vidmem %llu bytes kva %d scanout %d",
             s ? "yes" : "NO", s ? (unsigned)s->getSurfaceID() : 0u, s ? (unsigned)s->getWidth() : 0u, s ? (unsigned)s->getHeight() : 0u,
             s ? (unsigned)s->getBytesPerRow() : 0u, s ? (unsigned)s->getPixelFormat() : 0u,
             ro ? ro->getMetaClass()->getClassName() : "(none)",
             res ? (unsigned)*(const volatile unsigned short *)(kr + 0xb0) : 0u, res ? (unsigned)*(const volatile unsigned short *)(kr + 0xb2) : 0u,
             res ? *(const volatile unsigned int *)(kr + 0xb8) : 0u, res ? *(const volatile unsigned int *)(kr + 0xc0) : 0u,
             vm ? (unsigned long long)vm->fBytes : 0ull, (vm && vm->fKva) ? 1 : 0, vm ? (int)vm->fScanout : -1);
    }
    if (!s && vm && vm->fKva) {
        const unsigned char *rr = (const unsigned char *)res;
        w     = *(const volatile unsigned short *)(rr + 0xb0);
        h     = *(const volatile unsigned short *)(rr + 0xb2);
        pitch = *(const volatile unsigned int   *)(rr + 0xb8);
        if ((unsigned long long)pitch < 4ull * w) NVIOP_FAIL(kIOReturnBadArgument, "resource %ux%u: +0xb8 reads %u, which is not a row pitch (need >= %u) — not a surface buffer", w, h, pitch, 4u * w);
        if ((unsigned long long)h * pitch > vm->fBytes) NVIOP_FAIL(kIOReturnOverrun, "resource %ux%u pitch %u exceeds its %llu bytes", w, h, pitch, (unsigned long long)vm->fBytes);
        src = (const volatile unsigned int *)vm->fKva; fromRes = true;
#ifdef NMX_XEGFX
        if(head==3)hdmiSrcBytes=vm->fBytes;
#endif
    } else if (s &&
#ifdef NMX_XEGFX
               head!=3 &&
#endif
               nvAccelIopFlip(fb, head, s, this)) {
        OSAddAtomic64(1, &gCntIopSrcSurf); OSAddAtomic64(1, &gCntIopOk); OSAddAtomic64(1, &gCntIopOkHead[head]);
        return kIOReturnSuccess;
    } else if (s) {
        // A copied frame must come from the surface's newest pixels. Copying while they were still only in VRAM put a
        // stale, one-colour buffer on the panel every other frame: full-screen flicker, 5 of 40 flicker recordings
        // (1.13-1.14.1), xeaccel_iop_blank about half of every copied frame, never on machines whose frames all flip.
        // Such a frame now keeps the previous picture on the panel instead.
        if (!worker) {
            // a copied frame is read here, so its GPU work must be done first
#ifdef NMX_XEGFX
            if (head == 4) { if (!nvXeSwapWaitGpu(s)) return kIOReturnSuccess; } else
            if (head == 3) { if (!nvSurfWaitReady(s->getSurfaceID(),100)) return kIOReturnSuccess; } else
#endif
            nvSurfWaitReady(s->getSurfaceID());
            if (!nvAccelSurfCopyReady(s, head)) return kIOReturnSuccess;
        }
        const unsigned fmt = s->getPixelFormat();
        if (fmt != 0x42475241u) NVIOP_FAIL(kIOReturnUnsupported, "surface 0x%x format 0x%08x is not BGRA", s->getSurfaceID(), fmt);
        const unsigned long long W = s->getWidth(), H = s->getHeight(), P = s->getBytesPerRow();
        if (!W || !H || P < 4 || W > 16384 || H > 16384 || P > 16384ull * 8) NVIOP_FAIL(kIOReturnBadArgument, "surface geometry %llux%llu pitch %llu", W, H, P);
        if (P < 4 * W || (P & 3)) NVIOP_FAIL(kIOReturnBadArgument, "surface %llux%llu: row pitch %llu is under 4*W or not word-aligned", W, H, P);
        IOMemoryDescriptor *md = s->getMemoryDescriptor();
        if (!md) NVIOP_FAIL(kIOReturnNoMemory, "surface 0x%x has no memory descriptor", s->getSurfaceID());
#ifdef NMX_XEGFX
        if(head==3)hdmiSrcBytes=md->getLength();
#endif
        src = (const volatile unsigned int *)iopMapSurface(s->getSurfaceID(), md, H * P);
        if (!src) NVIOP_FAIL(kIOReturnVMError, "surface 0x%x would not prepare/map %llu bytes", s->getSurfaceID(), H * P);
        w = (unsigned)W; h = (unsigned)H; pitch = (unsigned)P;
#ifdef NMX_XEGFX
        if (worker) {
            if (nvXeSwapStart(this, fb, head, s, (const void *)src, w, h, pitch, turn.seq)) { turn.seq = 0; return kIOReturnSuccess; }
            if (!nvXeSwapWaitGpu(s)) return kIOReturnSuccess;   // no worker: the copy below, as before
            if (!nvAccelSurfCopyReady(s, head)) return kIOReturnSuccess;
        }
#endif
    } else {
        NVIOP_FAIL(kIOReturnUnsupported, "plane resource %p is not an NVResource with a CPU mapping, and there is no IOSurface", ro);
    }
    if (!w || !h || pitch < 4) NVIOP_FAIL(kIOReturnBadArgument, "source geometry %ux%u pitch %u", w, h, pitch);

    struct NVRMVramRequest q;
    for (unsigned i = 0; i < sizeof q; i++) ((volatile unsigned char *)&q)[i] = 0;
    q.version = NVRM_VRAM_ABI_VERSION;
    IOReturn ret = a->askFramebufferForScanout(&q, fb);
#ifdef NMX_XEGFX
    // Covers a physical unplug between initial admission and source mapping.
    if(XeHdmiDrain::drop(head,ret==kIOReturnOffline)){
        OSIncrementAtomic64(&gHdmiOfflineDrops);return kIOReturnSuccess;
    }
#endif
    if (ret != kIOReturnSuccess || !q.kva || q.pitch < 4 || !q.height) NVIOP_FAIL(kIOReturnNotReady, "framebuffer would not describe its scanout (0x%x kva %p pitch %u)", (unsigned)ret, q.kva, q.pitch);
    if (w != q.width || h != q.height) NVIOP_FAIL(kIOReturnBadArgument, "source %ux%u is not the scanout's %ux%u", w, h, q.width, q.height);

#ifdef NMX_XEGFX
    if(head==3) {
        // The second head owns an independent, pinned destination. Never fall
        // back to the panel, flip a surface, or copy destination padding.
        // A mirrored IOSurface may already be stored in X tiles by head A.
        if(!a->hdmiTarget(q))return kIOReturnBadArgument;
        const bool tiled=s&&!fromRes&&nvXeTileIs(s);
        const auto copy=XeHdmiPresent::plan((uintptr_t)src,hdmiSrcBytes,w,h,pitch,
            (uintptr_t)q.kva,q.actualSize,q.width,q.height,q.pitch);
        if(tiled){
            if(!XeHdmiPresent::canUntile(copy,w,h,pitch,q.pitch))return kIOReturnBadArgument;
            nvXeUntileRows((unsigned char*)q.kva,q.pitch,(const unsigned char*)src,h,pitch,w);
            OSAddAtomic64(1,&gCntXeTileCopy);
        }else{
            if(copy==XeHdmiPresent::Reject)return kIOReturnBadArgument;
            if(copy==XeHdmiPresent::Rows)for(unsigned y=0;y<h;++y)
                memcpy((uint8_t*)q.kva+uint64_t(y)*q.pitch,(const uint8_t*)src+uint64_t(y)*pitch,w*4u);
        }
        __asm__ volatile("sfence" ::: "memory");
        OSAddAtomic64(1,fromRes?&gCntIopSrcRes:&gCntIopSrcSurf);
        OSAddAtomic64(1,&gCntIopOk);OSAddAtomic64(1,&gCntIopOkHead[head]);
        return kIOReturnSuccess;
    }
#endif
    nvAccelIopHome(fb, head);
#ifdef NMX_XEGFX
    if (head == 4) nvXeFlipHome(fb);   // a copy on this thread: the plane back on the GOP's surface first
#endif
    const unsigned words = (((pitch < q.pitch) ? pitch : q.pitch) & ~3u) / 4;
    const unsigned spr = pitch / 4, dpr = q.pitch / 4;
    volatile unsigned int *d = (volatile unsigned int *)q.kva;
#ifdef NMX_XEGFX
    if (head == 4 && gIopVblSync) {
        nvXeIopCapture(d, dpr, w, h, 2);
        OSAddAtomic64(1, nvXeWaitVblank(a->fPCI, a->fPanelLines ? a->fPanelLines : h) ? &gCntIopVblHit : &gCntIopVblMiss);
        nvXeIopCapture(d, dpr, w, h, 3);   // anything written into the panel during the vblank (a kernel cursor) shows here
        const uint64_t t0 = mach_absolute_time();
        if (gIopClflush) nvXeIopClflush(src, (size_t)h * pitch);
        NVXeClk *clk = nvXeClkBefore(d, dpr, src, spr, w, h, s ? (unsigned)s->getSurfaceID() : 0u);
        if (!fromRes && nvXeTileIs(s)) { nvXeUntileRows((unsigned char *)q.kva, q.pitch, (const unsigned char *)src, h, pitch); OSAddAtomic64(1, &gCntXeTileCopy); }
        else if (pitch == q.pitch) memcpy((void *)d, (const void *)src, (size_t)h * pitch);
        else for (unsigned y = 0; y < h; y++)
            memcpy((void *)(d + (unsigned long)y * dpr), (const void *)(src + (unsigned long)y * spr), (size_t)words * 4);
        nvXeClkAfter(clk, src, spr, w, h);
        gIopCopyUs = (int)nvXeUs(t0);
        nvXeIopCapture(d, dpr, w, h, 1);
        nvXeIopCapLater(d, dpr, src, spr, w, h);
        if (gIopCopyUs > gIopCopyUsMax) gIopCopyUsMax = gIopCopyUs;
    } else if (!fromRes && nvXeTileIs(s)) {   // no vblank wait (debug.xeaccel_iop_vblsync=0), or another head: still X tiles
        nvXeUntileRows((unsigned char *)q.kva, q.pitch, (const unsigned char *)src, h, pitch); OSAddAtomic64(1, &gCntXeTileCopy);
    } else
#endif
    for (unsigned y = 0; y < h; y++) {
        const volatile unsigned int *sp = src + (unsigned long)y * spr;
        volatile unsigned int *dp = d + (unsigned long)y * dpr;
        for (unsigned x = 0; x < words; x++) dp[x] = sp[x];
    }
    OSAddAtomic64(1, fromRes ? &gCntIopSrcRes : &gCntIopSrcSurf);
    const SInt64 n = OSAddAtomic64(1, &gCntIopOk);
    const SInt64 nh = OSAddAtomic64(1, &gCntIopOkHead[head]);
    unsigned nz = 0, varied = 0; const unsigned first = src[0] & 0xffffffu;
    for (unsigned i = 0; i < 8; i++) for (unsigned j = 0; j < 8; j++) {
        unsigned sx = (w * (2 * j + 1)) / 16; if (sx >= spr) sx = spr - 1;
        const unsigned v = src[(unsigned long)((h * (2 * i + 1)) / 16) * spr + sx] & 0xffffffu;
        if (v) nz++;
        if (v != first) varied++;
    }
    if (!varied) {
        const SInt64 k = OSAddAtomic64(1, &gCntIopBlank);
        static SInt32 gBlankLogs;
        if (gBlankLogs < 40) {
            OSIncrementAtomic(&gBlankLogs);
            ALOG("iop: BLANK frame #%lld: %s %u %ux%u pitch %u, every sample %#08x (nonzero %u); txn opts %#llx dirty %#llx plane0 opts %#llx",
                 (long long)k + 1, fromRes ? "resource" : "surface", s ? s->getSurfaceID() : 0u, w, h, pitch, first, nz,
                 txn->getTransactionOptions(), txn->getTransactionDirtyBits(), txn->getPlaneTransactionOptions(0));
        }
    }
    if ((n <= 3 || n == 600 || nh == 0) && gIopK6Logs < 12) {
        OSIncrementAtomic(&gIopK6Logs);
        ALOG("iop: K6 transaction #%lld (head %u #%lld) on the panel: %ux%u pitch %u from %s — 64 samples: nonzero %u varied %u", (long long)n, head, (long long)nh, w, h, pitch,
             fromRes ? "our VRAM resource" : "the IOSurface's memory", nz, varied);
    }
    return kIOReturnSuccess;
}

static int nvacceliop_sysctl SYSCTL_HANDLER_ARGS
{
    int v = gNvIop;
    int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || req->newptr == 0) return err;
    NVAccel *a = NVAccel::gAccel;
    if (!a) return ENXIO;
    if (v) {
        OSDictionary *caps = OSDictionary::withCapacity(2);
        if (!caps) return ENOMEM;
        caps->setObject("DisplayPipeSupported", kOSBooleanTrue);
        caps->setObject("TransactionsSupported", kOSBooleanTrue);
        a->setProperty("IOAccelDisplayPipeCapabilities", caps);
        caps->release();
        gNvIop = 1;
        ALOG("iop: debug.xeaccel_iop=1 -- capabilities published, transaction hooks OPEN");
    } else {
        gNvIop = 0;
        a->removeProperty("IOAccelDisplayPipeCapabilities");
        ALOG("iop: debug.xeaccel_iop=0 -- capabilities removed, transaction hooks answer as the base class");
    }
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_iop, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN,
            NULL, 0, nvacceliop_sysctl, "I",
            "K3: 1 = publish IOAccelDisplayPipeCapabilities and perform display-pipe transactions, 0 = behave as the base class (default)");

#ifdef NMX_XEGFX
static int xeaccel_hdmi_bootbind_sysctl SYSCTL_HANDLER_ARGS {
    auto *a=NVAccel::gAccel;
    if(req->newptr)return EPERM;
    unsigned v=a?__atomic_load_n(&a->fHdmiBootBindReceipt,__ATOMIC_ACQUIRE):0;
    return SYSCTL_OUT(req,&v,sizeof v);
}
SYSCTL_PROC(_debug,OID_AUTO,xeaccel_hdmi_bootbind,CTLTYPE_INT|CTLFLAG_RD|CTLFLAG_LOCKED,
    nullptr,0,xeaccel_hdmi_bootbind_sysctl,"I","HDMI early bind receipt");
static int xeaccel_hdmi_earlycapture_sysctl SYSCTL_HANDLER_ARGS {
    auto *a=NVAccel::gAccel;
    if(req->newptr)return EPERM;
    unsigned v=a?__atomic_load_n(&a->fHdmiEarlyCapture,__ATOMIC_ACQUIRE):0;
    return SYSCTL_OUT(req,&v,sizeof v);
}
SYSCTL_PROC(_debug,OID_AUTO,xeaccel_hdmi_earlycapture,CTLTYPE_INT|CTLFLAG_RD|CTLFLAG_LOCKED,
    nullptr,0,xeaccel_hdmi_earlycapture_sysctl,"I","HDMI early capture: 0 absent, 1 matched, 2 exact parent confirmed");
SYSCTL_QUAD(_debug,OID_AUTO,xeaccel_hdmi_init_h3,CTLFLAG_RD|CTLFLAG_LOCKED,&gHdmiR2Init,"HDMI init calls");
SYSCTL_QUAD(_debug,OID_AUTO,xeaccel_hdmi_validate_h3,CTLFLAG_RD|CTLFLAG_LOCKED,&gHdmiR2Validate,"HDMI validate calls");
SYSCTL_QUAD(_debug,OID_AUTO,xeaccel_hdmi_submit_h3,CTLFLAG_RD|CTLFLAG_LOCKED,&gHdmiR2Submit,"HDMI submit calls");
SYSCTL_QUAD(_debug,OID_AUTO,xeaccel_hdmi_perform_h3,CTLFLAG_RD|CTLFLAG_LOCKED,&gHdmiR2Perform,"HDMI perform calls");
SYSCTL_QUAD(_debug,OID_AUTO,xeaccel_hdmi_offline_drops,CTLFLAG_RD|CTLFLAG_LOCKED,&gHdmiOfflineDrops,"HDMI physical-offline transactions retired with no copy");
static int xeaccel_hdmi_pipemode_sysctl SYSCTL_HANDLER_ARGS {
    auto *a=NVAccel::gAccel;
    if(req->newptr)return EPERM;
    unsigned v=a?__atomic_load_n(&a->fHdmiPipeModeReceipt,__ATOMIC_ACQUIRE):0;
    return SYSCTL_OUT(req,&v,sizeof v);
}
SYSCTL_PROC(_debug,OID_AUTO,xeaccel_hdmi_pipemode,CTLTYPE_INT|CTLFLAG_RD|CTLFLAG_LOCKED,
    nullptr,0,xeaccel_hdmi_pipemode_sysctl,"I","HDMI pipe mode: 0 off,1 active,2 activated,3 inactive,4 refused,5 deferred,6 running");
static int xeaccel_hdmi_stage_sysctl SYSCTL_HANDLER_ARGS {
    auto *a=NVAccel::gAccel;
    int v=a?__atomic_load_n(&a->fHdmiStage,__ATOMIC_ACQUIRE):0;
    int err=sysctl_handle_int(oidp,&v,0,req);
    if(err||!req->newptr)return err;
    if(!a)return ENXIO;
    // Only a profile-gated native parent can admit the prepare operation.
    return XeHdmiPresent::terminalSysctlError(a->hdmiCommand(v),EAGAIN,EBUSY);
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_hdmi_stage, CTLTYPE_INT|CTLFLAG_RW|CTLFLAG_LOCKED|CTLFLAG_KERN,
    nullptr,0,xeaccel_hdmi_stage_sysctl,"I","HDMI integration: 1 prepare, 2 bind pipe, 3 activate, 0 stop; one boot");
#endif
static int xeaccelfb_sysctl SYSCTL_HANDLER_ARGS
{
    int v = gNvAccelArmed;
    int err = sysctl_handle_int(oidp, &v, 0, req);
    if (err || req->newptr == 0) return err;
    NVAccel::triggerFromSysctl(v);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xeaccelfb, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN,
            NULL, 0, xeaccelfb_sysctl, "I",
            "register the NVIDIA framebuffer with the accelerator display machine (1 = found_framebuffer, 2 = family sweep)");
#define NVACCEL_CNT(nm, var, desc) SYSCTL_QUAD(_debug, OID_AUTO, nm, CTLFLAG_RD | CTLFLAG_LOCKED, (SInt64 *)&var, desc)
NVACCEL_CNT(xeaccel_vm_alloc,         gCntVmAlloc,        "NVVidMemory::allocPhysical successes");
NVACCEL_CNT(xeaccel_vm_alloc_bytes,   gCntVmAllocBytes,   "bytes of VRAM granted to NVVidMemory");
NVACCEL_CNT(xeaccel_vm_dealloc,       gCntVmDealloc,      "NVVidMemory::deallocPhysical calls with a handle");
NVACCEL_CNT(xeaccel_vm_dealloc_bytes, gCntVmDeallocBytes, "bytes of VRAM given back by NVVidMemory");
NVACCEL_CNT(xeaccel_vm_refused,       gCntVmRefused,      "allocPhysical refused by the framebuffer");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_vm_sticky, CTLFLAG_RW | CTLFLAG_LOCKED, &gVmSticky, 0, "1 = a surface keeps its VRAM across the family's dealloc/alloc (the memory the plugin draws into)");
NVACCEL_CNT(xeaccel_vm_parked,        gCntVmParked,       "VRAM kept when the family freed a surface's VRAM");
NVACCEL_CNT(xeaccel_vm_unparked,      gCntVmUnparked,     "allocations answered with the surface's kept VRAM");
NVACCEL_CNT(xeaccel_vm_park_released, gCntVmParkReleased, "kept VRAM released (resource freed or grown)");
NVACCEL_CNT(xeaccel_res_new,          gCntResNew,         "NVResource objects created");
NVACCEL_CNT(xeaccel_res_free,         gCntResFree,        "NVResource objects freed");
NVACCEL_CNT(xeaccel_map_commit,       gCntMapCommit,      "GPU page-table commits (MAP_MEMORY_DMA ok)");
NVACCEL_CNT(xeaccel_map_release,      gCntMapRelease,     "GPU page-table releases (UNMAP_ONLY)");
NVACCEL_CNT(xeaccel_map_free,         gCntMapFree,        "GPU VA ranges freed (nvAccelGpuVaFree)");
NVACCEL_CNT(xeaccel_iop_ok,           gCntIopOk,          "K3: display-pipe transactions copied to the panel");
NVACCEL_CNT(xeaccel_iop_ok_h0,        gCntIopOkHead[0],   "frames copied to head 0's panel");
NVACCEL_CNT(xeaccel_iop_ok_h1,        gCntIopOkHead[1],   "frames copied to head 1's panel");
NVACCEL_CNT(xeaccel_iop_ok_h2,        gCntIopOkHead[2],   "frames copied to head 2's panel");
NVACCEL_CNT(xeaccel_iop_ok_h3,        gCntIopOkHead[3],   "frames copied to head 3's panel");
NVACCEL_CNT(xeaccel_iop_ok_h4,        gCntIopOkHead[4],   "frames copied to head 4 (an Intel built-in panel, NMIntelFB)");
SYSCTL_UINT(_debug, OID_AUTO, xeaccel_heads_published, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &gNvHeadsPublished, 0,
            "bit i = head i's framebuffer has published to the accelerator");
SYSCTL_UINT(_debug, OID_AUTO, xeaccel_heads_registered, CTLFLAG_RD | CTLFLAG_LOCKED, &gNvHeadsRegistered, 0,
            "bit i = head i's framebuffer was handed to the display machine (found_framebuffer)");
SYSCTL_UINT(_debug, OID_AUTO, xeaccel_heads_piped, CTLFLAG_RD | CTLFLAG_LOCKED, &gNvHeadsPiped, 0,
            "bit i = head i has a display pipe that drives ITS OWN framebuffer (pipe+0x98 read back)");
static_assert(kNvMaxFB == 5, "kNvMaxFB changed: add debug.xeaccel_iop_ok_h<i> for every new head");
NVACCEL_CNT(xeaccel_iop_fail,         gCntIopFail,        "K3: transactions refused (see the capped iop: log lines)");
NVACCEL_CNT(xeaccel_iop_empty,        gCntIopEmpty,       "K3: transactions with no plane (gamma/options only)");
NVACCEL_CNT(xeaccel_iop_src_res,      gCntIopSrcRes,      "K3: frames sourced from our VRAM resource");
NVACCEL_CNT(xeaccel_iop_src_surf,     gCntIopSrcSurf,     "K3: frames sourced from the IOSurface memory");
NVACCEL_CNT(xeaccel_iop_blank,        gCntIopBlank,       "K6: frames copied whose 64 samples were all ONE colour (a blank frame)");
NVACCEL_CNT(xeaccel_iop_multiplane,   gCntIopMultiPlane,  "I-120: transactions that carried a plane other than 0 (never copied)");
#ifdef NMX_XEGFX
NVACCEL_CNT(xeaccel_xe_alias,         gCntXeAlias,        "I-120: writable surface mappings given to WindowServer");
NVACCEL_CNT(xeaccel_xe_alias_refused, gCntXeAliasRefused, "I-120: surface mappings refused (no surface, or it would not map)");
NVACCEL_CNT(xeaccel_xe_alias_live,    gCntXeAliasLive,    "I-120: surface mappings WindowServer still holds");
#endif
static SInt64 gCntIopCopySkip;
NVACCEL_CNT(xeaccel_iop_copy_skip,    gCntIopCopySkip,    "frames kept on the panel because the surface's newest pixels were not yet in system memory");
static int    gIopFlip = 0;
static SInt64 gCntIopFlip, gCntIopFlipHome, gCntIopFlipNo[8];
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_flip, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gIopFlip, 0, "1 = scan the composited IOSurface out of its own VRAM (no copy)");
NVACCEL_CNT(xeaccel_iop_flips,        gCntIopFlip,        "frames scanned out of the surface's own VRAM (zero copy)");
NVACCEL_CNT(xeaccel_iop_flip_home,    gCntIopFlipHome,    "flips back to the boot scanout before a copied frame");
NVACCEL_CNT(xeaccel_iop_flip_lock,    gCntIopFlipNo[3],   "copied because the accelerator lock was busy");
NVACCEL_CNT(xeaccel_iop_flip_novram,  gCntIopFlipNo[4],   "copied because the surface has no RM VRAM");
NVACCEL_CNT(xeaccel_iop_flip_stale,   gCntIopFlipNo[5],   "copied because system memory holds the newest copy");
NVACCEL_CNT(xeaccel_iop_flip_refused, gCntIopFlipNo[7],   "copied because the framebuffer refused the flip");
static SInt64 gCntIopUnwritten, gCntIopCopyUnwritten;
NVACCEL_CNT(xeaccel_iop_flip_unwritten, gCntIopUnwritten,     "copied because the family marked VRAM newest on a copy the plugin never wrote");
NVACCEL_CNT(xeaccel_iop_copy_unwritten, gCntIopCopyUnwritten, "copied frames that skipped the page-off because the plugin never wrote the VRAM copy");
// The two decisions the display pipe makes from the family's validity bits, kept as pure functions so they can be
// exercised outside the kernel (tools/test_iop_flip_gate.py). vramNewest is the family's bit (valid[6] & plane);
// sysmemCurrent is valid[0] & plane; pluginWrote is nvAccelPluginWrote(): the resource's recorded write cookie equals the
// allocation cookie of the VRAM it holds now.
// A zero-copy flip scans VRAM out directly, so it needs a VRAM copy that holds a frame: the family's bit alone is not
// enough, the plugin must have written it (its dirty escape sets both).
static inline bool nvAccelIopVramFlippable(bool vramNewest, bool pluginWrote) { return vramNewest && pluginWrote; }
// A copied frame is read from system memory. When the family says that copy is stale, the resource is paged off VRAM
// first; a VRAM copy the plugin never wrote holds nothing worth paging, and paging it would overwrite the pixels the
// plugin copied out. Such a surface is read as it is.
static inline bool nvAccelIopCopyNeedsPageoff(bool sysmemCurrent, bool pluginWrote) { return !sysmemCurrent && pluginWrote; }
static inline bool nvAccelPluginWrote(unsigned long long wroteCookie, unsigned long long allocCookie) { return wroteCookie != 0 && wroteCookie == allocCookie; }
static bool nvAccelResPluginWrote(NVResource *res) { NVVidMemory *vm = res ? nvres_vidmem(res) : nullptr; return vm && nvAccelPluginWrote(res->fPluginWroteCookie, vm->fAllocationCookie); }
static SInt64 gCntIopFlipHit, gCntIopFlipMiss;
NVACCEL_CNT(xeaccel_iop_flip_hit,     gCntIopFlipHit,     "swaps resolved from the cache (no accelerator lock)");
NVACCEL_CNT(xeaccel_iop_flip_miss,    gCntIopFlipMiss,    "swaps that resolved under the accelerator lock");
static int    gIopAsync = 1;

/*
 * Frame completion off WindowServer's thread. NVIDIA's display path never makes the compositor wait for the GPU: a flip
 * completes on the display engine's flip event, and a flip ordered behind a fence waits for it in a worker
 * (nvidia-drm-modeset.c:636/692). Here WindowServer waited for every composite to finish on the GPU before swapping
 * (issue #196: ~1.3 ms of each 6.9 ms frame at 144 Hz, ~95-105 presents/s). Now the plugin marks the surfaces a
 * WindowServer command buffer renders as pending when it commits and ready when the GPU has finished them, and the swap
 * waits for that here: on the async flip thread for a zero-copy flip, before reading for a copied frame. A mark answers
 * 0 while this is on; the plugin keeps WindowServer's own wait when it answers anything else.
 */
static int gSurfGpuOn = 1;
static SInt64 gCntSurfMarks, gCntSurfWaits, gCntSurfTimeouts;
static int gSurfWaitMaxUs;
struct NVSurfPending { unsigned int id; unsigned int seq; };
static NVSurfPending gSurfPend[32];
static unsigned int gSurfPendSeq;
static IOLock *gSurfPendLock;
static IOLock *nvSurfLock()
{
    if (!gSurfPendLock) { IOLock *l = IOLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gSurfPendLock)) IOLockFree(l); }
    return gSurfPendLock;
}
static void nvSurfMark(unsigned int id, bool pending)
{
    IOLock *l = nvSurfLock();
    if (!l || !id) return;
    IOLockLock(l);
    unsigned slot = 32, oldest = 0;
    for (unsigned i = 0; i < 32; i++) {
        if (gSurfPend[i].id == id) { slot = i; break; }
        if (slot == 32 && !gSurfPend[i].id) slot = i;
        if (gSurfPend[i].seq < gSurfPend[oldest].seq) oldest = i;
    }
    if (pending) {
        if (slot == 32) slot = oldest;   // 32 surfaces in flight at once is not a compositor; the oldest mark goes
        gSurfPend[slot].id = id; gSurfPend[slot].seq = ++gSurfPendSeq;
    } else if (slot < 32 && gSurfPend[slot].id == id) {
        gSurfPend[slot].id = 0;
        IOLockWakeup(l, gSurfPend, false);
    }
    IOLockUnlock(l);
    OSAddAtomic64(1, &gCntSurfMarks);
}
#ifdef NMX_XEGFX
// 0 = taken. Only WindowServer's own marks, so no other process can hold a swap (same rule as nvSurfGpuEscape)
static unsigned nvXeSurfMark(unsigned int id, bool pending)
{
    if (!gSurfGpuOn) return 1;
    char nm[32] = { 0 };
    proc_selfname(nm, sizeof nm);
    if (strcmp(nm, "WindowServer")) return 1;
    if (id) nvSurfMark(id, pending);
    return 0;
}
#endif
#ifdef NMX_XEGFX
// GPU clock floor while the desktop's frames are late. WindowServer's composites are waited for here, not on an i915 fence,
// so i915's own wait boost never runs and the GuC keeps the clock low for a load that comes in short bursts. A composite
// that took boost_us or more raises the minimum clock; it goes back boost_hold_ms after the last late one. The thread call
// is the only one that changes the clock. (Idea seen in the ArrowWhatever and cnkzlyr forks; written from scratch.)
// On by default; boot-arg xegfxboost=0 turns it off at start, a value above 1 sets boost_max_ms, which ends it for a load that stays late, like a video (xe_boost.h).
// 10 s: longer than an animation or a window being dragged. With a video at 3840x2160 every frame is late, and the floor stayed up for nothing: 0.4 to 1 W more on battery (G15, 2026-12-27).
#include "xe_boost.h"
static int gXeBoostOn = 1, gXeBoostUs = 4000, gXeBoostHoldMs = 200, gXeBoostMhz = 0, gXeBoostMaxMs = 10000;
static struct xe_boost_run gXeBoostRunNow;        // WindowServer's waits only; two at once can at worst start a new run
static SInt64 gCntXeBoostSteady;
static volatile int gXeBoostNow;                  // MHz of the floor in force, 0 = none
static SInt64 gCntXeBoosts, gCntXeBoostLate;
static struct thread_call *gXeBoostCall;
static volatile SInt32 gXeBoostBusy;              // the call is scheduled or running
static volatile uint64_t gXeBoostUntil;
static int nvXeGtMin(unsigned mhz, unsigned *was, unsigned *top)
{
    IOService *res = nvXeResident(); int err = ENXIO;
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("xgGtMin");
    if (res && sym && res->callPlatformFunction(sym, false, (void *)(uintptr_t)mhz, was, top, &err) != kIOReturnSuccess) err = ENXIO;
    if (sym) sym->release();
    return err;
}
static void nvXeBoostRun(void *, void *)
{
    static unsigned saved;
    unsigned was = 0, top = 0;
    const uint64_t until = __atomic_load_n(&gXeBoostUntil, __ATOMIC_ACQUIRE);
    if (gXeBoostOn && mach_absolute_time() < until) {
        if (!gXeBoostNow && !nvXeGtMin(0, &was, &top) && top) {
            const unsigned want = gXeBoostMhz > 0 && (unsigned)gXeBoostMhz < top ? (unsigned)gXeBoostMhz : top;
            if (want > was) {
                saved = was;
                if (!nvXeGtMin(want, &was, &top)) { gXeBoostNow = (int)want; OSAddAtomic64(1, &gCntXeBoosts); }
            }
        }
        if (gXeBoostNow) { thread_call_enter_delayed(gXeBoostCall, until); return; }
    } else if (gXeBoostNow) {
        // back to what it was, unless someone wrote another minimum meanwhile; a refusal is tried again in a second
        if (!nvXeGtMin(0, &was, &top) && (was != (unsigned)gXeBoostNow || !nvXeGtMin(saved, &was, &top))) gXeBoostNow = 0;
        else { uint64_t dl; clock_interval_to_deadline(1, kSecondScale, &dl); thread_call_enter_delayed(gXeBoostCall, dl); return; }
    }
    __atomic_store_n(&gXeBoostBusy, 0, __ATOMIC_RELEASE);
}
static void nvXeBoostNote(uint64_t us)
{
    if (!gXeBoostOn || us < (uint64_t)(gXeBoostUs > 500 ? gXeBoostUs : 500)) return;
    OSAddAtomic64(1, &gCntXeBoostLate);
    const uint32_t hold = (uint32_t)(gXeBoostHoldMs > 20 ? (gXeBoostHoldMs < 5000 ? gXeBoostHoldMs : 5000) : 20);
    uint64_t until, holdAbs, maxAbs = 0; clock_interval_to_deadline(hold, kMillisecondScale, &until);
    clock_interval_to_absolutetime_interval(hold, kMillisecondScale, &holdAbs);
    if (gXeBoostMaxMs > 0) clock_interval_to_absolutetime_interval((uint32_t)(gXeBoostMaxMs < 60000 ? gXeBoostMaxMs : 60000), kMillisecondScale, &maxAbs);
    if (!xe_boost_keep(&gXeBoostRunNow, mach_absolute_time(), holdAbs, maxAbs)) { OSAddAtomic64(1, &gCntXeBoostSteady); return; }
    __atomic_store_n(&gXeBoostUntil, until, __ATOMIC_RELEASE);
    if (!OSCompareAndSwap(0, 1, &gXeBoostBusy)) return;
    if (!gXeBoostCall) gXeBoostCall = thread_call_allocate(nvXeBoostRun, nullptr);
    if (gXeBoostCall) thread_call_enter(gXeBoostCall); else __atomic_store_n(&gXeBoostBusy, 0, __ATOMIC_RELEASE);
}
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeBoostOn, 0, "1 = raise the GPU's minimum clock while composites are late (0 = off, the default)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost_us, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeBoostUs, 0, "a composite waited for this long is late, us");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost_hold_ms, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeBoostHoldMs, 0, "the floor stays this long after the last late composite, ms");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost_mhz, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeBoostMhz, 0, "the floor, MHz (0 = the GPU's top clock)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost_max_ms, CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_KERN, &gXeBoostMaxMs, 0, "a load late for longer than this is steady and gets no floor, ms (0 = no limit)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_boost_now, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, (int *)&gXeBoostNow, 0, "the floor in force, MHz (0 = none)");
NVACCEL_CNT(xeaccel_boosts,     gCntXeBoosts,    "times the floor was raised");
NVACCEL_CNT(xeaccel_boost_late, gCntXeBoostLate, "composites that were late");
NVACCEL_CNT(xeaccel_boost_steady, gCntXeBoostSteady, "late composites of a load past boost_max_ms");
#endif
static bool nvSurfWaitReady(unsigned int id, unsigned waitMs)
{
    IOLock *l = gSurfPendLock;
    if (!l || !id || !gSurfGpuOn) return true;   // switched off: marks left from before never hold a swap
    uint64_t start = mach_absolute_time(), deadline = 0;
    clock_interval_to_deadline(waitMs, kMillisecondScale, &deadline);
    bool waited = false, ready = true;
    IOLockLock(l);
    for (;;) {
        unsigned i = 0;
        while (i < 32 && gSurfPend[i].id != id) i++;
        if (i == 32) break;
        if (mach_absolute_time() >= deadline) { gSurfPend[i].id = 0; ready = false; break; }
        waited = true;
        IOLockSleepDeadline(l, gSurfPend, deadline, THREAD_UNINT);
    }
    IOLockUnlock(l);
    if (waited) {
        uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
        if ((int)(ns / 1000) > gSurfWaitMaxUs) gSurfWaitMaxUs = (int)(ns / 1000);
        OSAddAtomic64(1, ready ? &gCntSurfWaits : &gCntSurfTimeouts);
#ifdef NMX_XEGFX
        nvXeBoostNote(ns / 1000);
#endif
    }
    return ready;
}
SYSCTL_INT(_debug, OID_AUTO, xeaccel_surface_gpu, CTLFLAG_RD | CTLFLAG_LOCKED, &gSurfGpuOn, 0, "1 = WindowServer swaps wait for GPU completion here (same value as xeaccel_surface_gpu_on)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_surface_gpu_on, CTLFLAG_RW | CTLFLAG_LOCKED, &gSurfGpuOn, 0, "0 = WindowServer waits for its own composites again (the plugin re-asks every second)");
NVACCEL_CNT(xeaccel_surface_gpu_marks,    gCntSurfMarks,    "pending/ready marks from WindowServer");
NVACCEL_CNT(xeaccel_surface_gpu_waits,    gCntSurfWaits,    "swaps that waited here for their composite to finish");
NVACCEL_CNT(xeaccel_surface_gpu_timeouts, gCntSurfTimeouts, "swaps whose composite did not finish within the wait (100 ms; Intel panel worker 1 s)");
SYSCTL_INT(_debug, OID_AUTO, xeaccel_surface_gpu_wait_max_us, CTLFLAG_RD | CTLFLAG_LOCKED, &gSurfWaitMaxUs, 0, "longest swap wait for a composite, us");
static SInt64 gCntIopAsync, gCntIopAsyncRefused, gCntIopAsyncDrop;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_iop_async, CTLFLAG_RW | CTLFLAG_LOCKED, &gIopAsync, 0, "1 = the swap runs on a thread call and completes through signalTransactionInterrupt (Apple's shape); 0 = the earlier synchronous flip");
NVACCEL_CNT(xeaccel_iop_async_flips,   gCntIopAsync,        "swaps completed asynchronously");
NVACCEL_CNT(xeaccel_iop_async_refused, gCntIopAsyncRefused, "async swaps NVKMS refused (that frame stayed off the panel)");
NVACCEL_CNT(xeaccel_iop_async_drop,    gCntIopAsyncDrop,    "frames dropped because a flip was still in flight past a refresh period");
static SInt64 gCntIopLate;
NVACCEL_CNT(xeaccel_iop_late,          gCntIopLate,         "frames kept on the panel because the previous flip had not reached it yet (framebuffer answered busy)");
static int gCrcHead = 0;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_crc_head, CTLFLAG_RW | CTLFLAG_LOCKED, &gCrcHead, 0, "b85k-crc: which head debug.xeaccel_crc reads");
static int xeaccel_crc_sysctl SYSCTL_HANDLER_ARGS;
SYSCTL_PROC(_debug, OID_AUTO, xeaccel_crc, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, xeaccel_crc_sysctl, "I",
            "b85k-crc: display CRC32 of what head xeaccel_crc_head is showing (0 = unavailable)");
static bool gSysctlInstalled = false;
static void nvaccelInstallSysctl(void)
{
    if (gSysctlInstalled) return;
#if defined(NMX_ACCEL) && !defined(NMX_XEGFX)
    // only this one: the NVIDIA accelerator may be loaded too, and owns the debug.nvaccel* names
    sysctl_register_oid(&sysctl__debug_nmxaccel_headless);
    gSysctlInstalled = true;
#else
#ifdef NMX_XEGFX
    // over XeGfx (BIOS Hybrid): the NVIDIA GPU is off the bus, so NVAccel never starts and the names are free
    sysctl_register_oid(&sysctl__debug_nmxaccel_headless);
#endif
    sysctl_register_oid(&sysctl__debug_xeaccelfb);
#ifdef NMX_XEGFX
    { int d = 0; if (PE_parse_boot_argn("xegfxdual", &d, sizeof d)) gXeDual = d ? 1 : 0; }
    sysctl_register_oid(&sysctl__debug_xeaccel_dual);
    { int hdmi=0;if(PE_parse_boot_argn("xeintelfbhdmi",&hdmi,sizeof hdmi)&&hdmi==1)
        {sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_stage);sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_bootbind);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_earlycapture);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_pipemode);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_init_h3);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_validate_h3);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_submit_h3);
         sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_perform_h3);sysctl_register_oid(&sysctl__debug_xeaccel_hdmi_offline_drops);} }
#endif
#ifndef NMX_ACCEL
    sysctl_register_oid(&sysctl__debug_xeaccel_headless);
#endif
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_alloc);       sysctl_register_oid(&sysctl__debug_xeaccel_vm_alloc_bytes);
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_dealloc);     sysctl_register_oid(&sysctl__debug_xeaccel_vm_dealloc_bytes);
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_refused);
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_sticky);
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_parked);      sysctl_register_oid(&sysctl__debug_xeaccel_vm_unparked);
    sysctl_register_oid(&sysctl__debug_xeaccel_vm_park_released);
    sysctl_register_oid(&sysctl__debug_xeaccel_res_new);        sysctl_register_oid(&sysctl__debug_xeaccel_res_free);
    sysctl_register_oid(&sysctl__debug_xeaccel_map_commit);     sysctl_register_oid(&sysctl__debug_xeaccel_map_release);
    sysctl_register_oid(&sysctl__debug_xeaccel_map_free);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok);         sysctl_register_oid(&sysctl__debug_xeaccel_iop_fail);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_empty);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_src_res);    sysctl_register_oid(&sysctl__debug_xeaccel_iop_src_surf);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_blank); sysctl_register_oid(&sysctl__debug_xeaccel_iop_multiplane);
#ifdef NMX_XEGFX
    sysctl_register_oid(&sysctl__debug_xeaccel_xe_alias); sysctl_register_oid(&sysctl__debug_xeaccel_xe_alias_refused); sysctl_register_oid(&sysctl__debug_xeaccel_xe_alias_live);
#endif
      sysctl_register_oid(&sysctl__debug_xeaccel_iop_copy_skip);
#ifdef NMX_XEGFX
    nvXeVblSysctls();
#endif
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip);       sysctl_register_oid(&sysctl__debug_xeaccel_iop_flips);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_home);  sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_lock);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_novram); sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_stale);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_unwritten); sysctl_register_oid(&sysctl__debug_xeaccel_iop_copy_unwritten);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_refused);
    sysctl_register_oid(&sysctl__debug_xeaccel_crc_head);       sysctl_register_oid(&sysctl__debug_xeaccel_crc);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_hit);   sysctl_register_oid(&sysctl__debug_xeaccel_iop_flip_miss);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_async);      sysctl_register_oid(&sysctl__debug_xeaccel_iop_async_flips);
    { extern struct sysctl_oid sysctl__debug_xeaccel_svdiag; sysctl_register_oid(&sysctl__debug_xeaccel_svdiag); }
    sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu);    sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu_on);
    sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu_marks); sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu_waits);
#ifdef NMX_XEGFX
    sysctl_register_oid(&sysctl__debug_xeaccel_boost); sysctl_register_oid(&sysctl__debug_xeaccel_boost_us); sysctl_register_oid(&sysctl__debug_xeaccel_boost_hold_ms);
    { int b = 0; if (PE_parse_boot_argn("xegfxboost", &b, sizeof b)) { gXeBoostOn = b > 0; if (b > 1) gXeBoostMaxMs = b; } }
    sysctl_register_oid(&sysctl__debug_xeaccel_boost_max_ms); sysctl_register_oid(&sysctl__debug_xeaccel_boost_steady);
    sysctl_register_oid(&sysctl__debug_xeaccel_boost_mhz); sysctl_register_oid(&sysctl__debug_xeaccel_boost_now); sysctl_register_oid(&sysctl__debug_xeaccel_boosts); sysctl_register_oid(&sysctl__debug_xeaccel_boost_late);
#endif
    sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu_timeouts); sysctl_register_oid(&sysctl__debug_xeaccel_surface_gpu_wait_max_us);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_async_refused); sysctl_register_oid(&sysctl__debug_xeaccel_iop_async_drop);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_late);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok_h0);      sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok_h1);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok_h2);      sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok_h3);
    sysctl_register_oid(&sysctl__debug_xeaccel_iop_ok_h4);      sysctl_register_oid(&sysctl__debug_xeaccel_igpu);
#ifdef NMX_XEGFX
    { extern struct sysctl_oid sysctl__debug_xeaccel_scanout_copies; sysctl_register_oid(&sysctl__debug_xeaccel_scanout_copies); }
    { extern struct sysctl_oid sysctl__debug_xeaccel_scanout_last_us, sysctl__debug_xeaccel_scanout_max_us,
          sysctl__debug_xeaccel_scanout_sum_us, sysctl__debug_xeaccel_scanout_self;
      sysctl_register_oid(&sysctl__debug_xeaccel_scanout_last_us); sysctl_register_oid(&sysctl__debug_xeaccel_scanout_max_us);
      sysctl_register_oid(&sysctl__debug_xeaccel_scanout_sum_us);  sysctl_register_oid(&sysctl__debug_xeaccel_scanout_self); }
    { extern struct sysctl_oid sysctl__debug_xeaccel_pipe_init, sysctl__debug_xeaccel_pipe_validate,
          sysctl__debug_xeaccel_pipe_complete, sysctl__debug_xeaccel_pipe_perform;
      sysctl_register_oid(&sysctl__debug_xeaccel_pipe_init);     sysctl_register_oid(&sysctl__debug_xeaccel_pipe_validate);
      sysctl_register_oid(&sysctl__debug_xeaccel_pipe_complete); sysctl_register_oid(&sysctl__debug_xeaccel_pipe_perform); }
    sysctl_register_oid(&sysctl__debug_xeaccel_drm_calls);   // <wtl/>
    nvXeTraceStart();
#endif
    sysctl_register_oid(&sysctl__debug_xeaccel_heads_published); sysctl_register_oid(&sysctl__debug_xeaccel_heads_registered);
    sysctl_register_oid(&sysctl__debug_xeaccel_heads_piped);
    gSysctlInstalled = true;
    ALOG("sysctl debug.xeaccelfb installed -- `sudo sysctl -w debug.xeaccelfb=1` registers the framebuffer");
#endif
}

static inline void nvAccelZero(void *p, unsigned long n)
{ volatile unsigned char *b = (volatile unsigned char *)p; while (n--) *b++ = 0; }

static struct NVRMRmHandles gRmHandles;
static bool                 gRmHandlesValid;

static unsigned nvRmHandlesLogged;

static bool nvAccelRmHandles(struct NVRMRmHandles *out)
{
    if (gRmHandlesValid) { *out = gRmHandles; return true; }
    NVAccel *a = NVAccel::gAccel;
    if (!a) {
        if (nvRmHandlesLogged < 8) { nvRmHandlesLogged++;
            ALOG("nvAccelRmHandles: no NVAccel instance yet -- too early"); }
        return false;
    }
    if (!a->fFB) {
        if (nvRmHandlesLogged < 8) { nvRmHandlesLogged++;
            ALOG("nvAccelRmHandles: no framebuffer has published yet -- will retry"); }
        return false;
    }
    const OSSymbol *sym = OSSymbol::withCStringNoCopy(NVRM_GPUVA_FN_HANDLES);
    if (!sym) {
        if (nvRmHandlesLogged < 8) { nvRmHandlesLogged++;
            ALOG("nvAccelRmHandles: OSSymbol allocation failed"); }
        return false;
    }
    struct NVRMRmHandles h;
    nvAccelZero(&h, sizeof h);
    h.version = NVRM_GPUVA_ABI_VERSION;
    IOReturn r = a->fFB->callPlatformFunction(sym, false, &h, nullptr, nullptr, nullptr);
    sym->release();
    if (r != kIOReturnSuccess || !h.kapiDevice) {
        if (nvRmHandlesLogged < 8) { nvRmHandlesLogged++;
            ALOG("nvAccelRmHandles: framebuffer gave no kapi device (ret 0x%x, kapiDevice %p)",
                 (unsigned)r, h.kapiDevice); }
        return false;
    }
    gRmHandles = h; gRmHandlesValid = true;
    ALOG("RM handles: kapiDevice %p (hClient/hDevice resolved inside NVRM by name) "
         "*** the accelerator can now build GPU page tables ***", h.kapiDevice);
    *out = h;
    return true;
}

static IOService *nvAccelNVRM()
{
    NVAccel *a = NVAccel::gAccel;
    if (!a) return nullptr;
    if (!a->fNVRM) {
        OSDictionary *m = IOService::serviceMatching("NVRM");
        if (m) a->fNVRM = IOService::waitForMatchingService(m, 100ULL * 1000 * 1000);
    }
    return a->fNVRM;
}

static IOReturn nvAccelGpuVaCall(const char *fn, struct NVRMGpuVaRequest *g)
{
    IOService *nvrm = nvAccelNVRM();
    if (!nvrm) return kIOReturnNotAttached;
    const OSSymbol *sym = OSSymbol::withCStringNoCopy(fn);
    if (!sym) return kIOReturnNoMemory;
    IOReturn r = nvrm->callPlatformFunction(sym, false, g, nullptr, nullptr, nullptr);
    sym->release();
    return r;
}

#define NVRM_SS_KERNEL_ABI 1
#include "../nvrm_surfshare_abi.h"
extern "C" {
void *_ZN13IOSurfaceRoot13lookupSurfaceEjP4task(void *root, unsigned int id, task_t task);
void *_ZN22IOGraphicsAccelerator223deviceCacheForIOSurfaceEP9IOSurfacej(void *accel, void *surface, unsigned int plane);
void  _ZN16IOAccelVidMemory4wireEv(void *vidmem);
void  _ZN20IOSurfaceDeviceCache10setCurrentEv(void *cache);
void *_ZNK9IOSurface19getMemoryDescriptorEv(void *surface);
unsigned int _ZNK9IOSurface12getSurfaceIDEv(void *surface);
void  _ZN22IOGraphicsAccelerator29lock_busyEv(void *accel);
void  _ZN22IOGraphicsAccelerator211unlock_busyEv(void *accel);
}
static bool nvFamLock(NVAccel *a, bool tryOnly)
{
    unsigned char *b = (unsigned char *)a;
    IOLock *lk = *(IOLock *volatile *)(b + 0x88);
    if (!lk) return false;
    if (tryOnly) { if (!IOLockTryLock(lk)) return false; }
    else {
        OSIncrementAtomic((volatile SInt32 *)(b + 0x90));
        IOLockLock(lk);
        OSDecrementAtomic((volatile SInt32 *)(b + 0x90));
    }
    _ZN22IOGraphicsAccelerator29lock_busyEv(a);
    a->acceleratorDidLock("", 0);
    return true;
}
static void nvFamUnlock(NVAccel *a)
{
    a->acceleratorWillUnlock("", 0);
    _ZN22IOGraphicsAccelerator211unlock_busyEv(a);
    IOLockUnlock(*(IOLock *volatile *)((unsigned char *)a + 0x88));
}
static unsigned gNVSVLockMiss;
enum { kNVSVPend = 512 };
static unsigned gNVSVPendId[kNVSVPend];
static NVResource *gNVSVPendResource[kNVSVPend];
static IOSimpleLock *gNVSVPendLock;
static bool nvSVPend(unsigned id, int op, NVResource *resource = nullptr)
{
    if (!id) return op == 1 ? false : false;
    if (!gNVSVPendLock) return op == 1 ? false : false;
    bool r = false; int freeSlot = -1;
    IOSimpleLockLock(gNVSVPendLock);
    for (int i = 0; i < kNVSVPend; i++) {
        if (gNVSVPendId[i] == id) {
            r = true;
            if (op == 0) { gNVSVPendId[i] = 0; gNVSVPendResource[i] = nullptr; }
            else if (op == 1) gNVSVPendResource[i] = resource;
            break;
        }
        if (!gNVSVPendId[i] && freeSlot < 0) freeSlot = i;
    }
    if (op == 1 && !r) { if (freeSlot >= 0) { gNVSVPendId[freeSlot] = id; gNVSVPendResource[freeSlot] = resource; r = true; } }
    else if (op == 1) r = true;
    IOSimpleLockUnlock(gNVSVPendLock);
    return r;
}
// A pending mark belongs to the resource that last dirtied the surface. Never
// dereference a device cache during destruction, or clear a newer owner's mark.
static void nvSVForgetResource(NVResource *resource)
{
    if (!resource || !gNVSVPendLock) return;
    IOSimpleLockLock(gNVSVPendLock);
    for (unsigned i = 0; i < kNVSVPend; i++) if (gNVSVPendResource[i] == resource) {
        gNVSVPendId[i] = 0;
        gNVSVPendResource[i] = nullptr;
    }
    IOSimpleLockUnlock(gNVSVPendLock);
}
static void    *gNVSVRoot;
static unsigned gNVSVOk, gNVSVRefused;
static inline void nvSVZero(void *p, unsigned long n) { volatile unsigned char *b = (volatile unsigned char *)p; while (n--) *b++ = 0; }

static unsigned gNVSVDirty, gNVSVDirtyRefused, gNVSVPageoff, gNVSVPageoffFail;
// sysctl debug.xeaccel_svdiag=N logs the next N surface dirty marks and page-offs (surface, result, path); 0 = off
static int gSVDiag;
SYSCTL_INT(_debug, OID_AUTO, xeaccel_svdiag, CTLFLAG_RW | CTLFLAG_LOCKED, &gSVDiag, 0, "log the next N surface dirty marks and page-offs");
static bool nvSVDiag() { return gSVDiag > 0 && OSDecrementAtomic(&gSVDiag) > 0; }
static unsigned nvAccelSurfDirty(void *cache, NVResource *res, unsigned plane)
{
    volatile unsigned char *r = (volatile unsigned char *)res;
    unsigned char type = r[0x14];
    unsigned int fl = *(volatile unsigned int *)(r + 0xc);
    volatile unsigned short *valid = *(unsigned short *volatile *)(r + 0x30);
    if (type != 0xc0 || (fl & 0x8000) || !valid || plane > 15) return NVRM_SS_NO_CACHE;
    if (!gNVSVPendLock) gNVSVPendLock = IOSimpleLockAlloc();
    if (!nvSVPend(_ZNK9IOSurface12getSurfaceIDEv(*(void *volatile *)((unsigned char *)cache + 0x10)), 1, res)) return NVRM_SS_NO_CACHE;
    _ZN20IOSurfaceDeviceCache10setCurrentEv(cache);
    valid[6] |= (unsigned short)(1u << plane);
    valid[0] &= (unsigned short)~(1u << plane);
    { NVVidMemory *vm = nvres_vidmem(res); res->fPluginWroteCookie = vm ? vm->fAllocationCookie : 0; }
    return 0;
}
// The caller holds the accelerator family lock. The plugin can still write a
// retained allocation after the family unwires it; make that same backing active
// before marking the GPU copy current. Never allocate fresh memory for this case.
static bool nvAccelRestoreParkedForDirty(NVResource *res, NVVidMemory *vm, unsigned plane)
{
    if (!res || !vm || vm->fRmHandle || !vm->fParkHandle) return true;
    const volatile unsigned char *r = (const volatile unsigned char *)res;
    const unsigned flags = *(const volatile unsigned *)(r + 0xc);
    const volatile unsigned short *valid = *(unsigned short *volatile const *)(r + 0x30);
    const unsigned long long want = *(const volatile unsigned long long *)((const unsigned char *)vm + 0x40);
    if (vm->fScanout || r[0x14] != 0xc0 || (flags & 0x8000) || !valid || plane > 15 ||
        !want || vm->fParkBytes < want || !vm->fParkPhys || !vm->fParkKva)
        return true;  // Preserve the original refusal and CPU-copy fallback.
    void *const handle = vm->fParkHandle;
    void *const mapping = vm->fParkKva;
    const unsigned long long bytes = vm->fParkBytes, phys = vm->fParkPhys, cookie = vm->fParkCookie;
    // IOAccelVidMemory::wire calls allocPhysical and updates family accounting;
    // it does not page CPU pixels in. The size check above selects allocPhysical's
    // retained-allocation branch, which moves the existing backing without copying.
    _ZN16IOAccelVidMemory4wireEv(vm);
    return vm->fRmHandle == handle && vm->fKva == mapping && vm->fPhys == phys &&
        vm->fBytes == bytes && vm->fAllocationCookie == cookie && !vm->fParkHandle;
}
// The marks arrive through NVK's surface escape (NVRM_ESC_SURF_DIRTY with plane NVRM_SS_PLANE_GPU_MARK | pending): the
// WindowServer sandbox denies sysctl writes. Only WindowServer's own marks are taken, so no other process can hold a swap.
static unsigned nvSurfGpuEscape(const struct NVRMSurfShareEsc *p)
{
    if (!gSurfGpuOn) return NVRM_SS_OFF;
    char nm[32] = { 0 };
    proc_selfname(nm, sizeof nm);
    if (strcmp(nm, "WindowServer")) return NVRM_SS_OFF;
    if (p->surfaceID) nvSurfMark(p->surfaceID, (p->plane & 1u) != 0);
    return 0;
}
static IOReturn nvAccelSurfVram(struct NVRMSurfShareEsc *p, task_t task, unsigned cmd)
{
    if (p->version == NVRM_SURFSHARE_VERSION && cmd == NVRM_ESC_SURF_DIRTY && (p->plane & NVRM_SS_PLANE_GPU_MARK)) {
        p->hSrcClient = p->hSrcMemory = 0;
        p->status = nvSurfGpuEscape(p);
        return kIOReturnSuccess;
    }
    p->hSrcClient = p->hSrcMemory = 0;
    if (p->version != NVRM_SURFSHARE_VERSION) { p->status = NVRM_SS_BAD_VERSION; return kIOReturnSuccess; }
    // The plugin re-marks a surface after its last GPU write on the thread that releases the pending marks. A page-off
    // waiting for one of those marks holds the accelerator lock, so that re-mark must not wait for the lock: it is
    // dropped instead, and the mark taken at commit stands.
    const bool tryOnly = cmd == NVRM_ESC_SURF_DIRTY && (p->plane & NVRM_SS_PLANE_TRYLOCK);
    p->plane &= ~(NVRM_SS_PLANE_TRYLOCK | NVRM_SS_PLANE_GPU_MARK);
    // plane is a full uint32 from the caller and reaches IOGraphicsAccelerator2::deviceCacheForIOSurface
    // below. The plane > 15 refusals further down run after that call, and only on the dirty path.
    if (p->plane > 15) { p->status = NVRM_SS_NO_CACHE; return kIOReturnSuccess; }
    NVAccel *a = NVAccel::gAccel;
    struct NVRMRmHandles h; nvSVZero(&h, sizeof h);
    if (!task || !a || !nvAccelRmHandles(&h)) { p->status = NVRM_SS_OFF; return kIOReturnSuccess; }
    if (!gNVSVRoot) {
        OSDictionary *m = IOService::serviceMatching("IOSurfaceRoot");
        if (m) { gNVSVRoot = IOService::waitForMatchingService(m, 5ULL * 1000 * 1000 * 1000); m->release(); }
        if (!gNVSVRoot) { p->status = NVRM_SS_OFF; return kIOReturnSuccess; }
    }
    void *surf = _ZN13IOSurfaceRoot13lookupSurfaceEjP4task(gNVSVRoot, p->surfaceID, task);
    if (!surf) { p->status = NVRM_SS_NO_SURFACE; gNVSVRefused++; return kIOReturnSuccess; }
    if (!nvFamLock(a, tryOnly)) { ((OSObject *)surf)->release(); p->status = tryOnly ? NVRM_SS_BUSY : NVRM_SS_OFF; return kIOReturnSuccess; }
    void *cache = _ZN22IOGraphicsAccelerator223deviceCacheForIOSurfaceEP9IOSurfacej((void *)a, surf, p->plane);
    OSObject *ctx = cache ? *(OSObject *volatile *)((unsigned char *)cache + 0x20) : nullptr;
    NVResource *res = OSDynamicCast(NVResource, ctx);
    NVVidMemory *vm = res ? nvres_vidmem(res) : nullptr;
    if (cmd == NVRM_ESC_SURF_DIRTY) {
        const bool sameBacking = nvAccelRestoreParkedForDirty(res, vm, p->plane);
        p->status = (sameBacking && cache && res && vm && vm->fRmHandle)
            ? nvAccelSurfDirty(cache, res, p->plane) : NVRM_SS_NO_CACHE;
        if (p->status == 0) gNVSVDirty++; else gNVSVDirtyRefused++;
        if (nvSVDiag()) ALOG("SVDIAG dirty surface %u plane %u -> %#x (cache %d res %d vm %d)", p->surfaceID, p->plane, p->status,
                             cache ? 1 : 0, res ? 1 : 0, (vm && vm->fRmHandle) ? 1 : 0);
        if (gNVSVDirty + gNVSVDirtyRefused <= 6 || ((gNVSVDirty + gNVSVDirtyRefused) & 4095) == 0)
            ALOG("surfvram dirty: surface %u plane %u type 0x%x -> %#x (dirty %u, refused %u)", p->surfaceID, p->plane,
                 res ? (unsigned)((volatile unsigned char *)res)[0x14] : 0u, p->status, gNVSVDirty, gNVSVDirtyRefused);
        if (cache) ((OSObject *)cache)->release();
        nvFamUnlock(a);
        ((OSObject *)surf)->release();
        return kIOReturnSuccess;
    }
    if (vm && !vm->fRmHandle && !vm->fScanout) _ZN16IOAccelVidMemory4wireEv(vm);
    if (!cache || !res) p->status = NVRM_SS_NO_CACHE;
    else if (!vm || !vm->fRmHandle || !vm->fBytes) p->status = NVRM_SS_NO_VRAM;
    else if (p->size > vm->fBytes) p->status = NVRM_SS_TOO_SMALL;
    else {
        struct NVRMSurfShareRm g; nvSVZero(&g, sizeof g);
        g.version = NVRM_SS_RM_VERSION; g.op = NVRM_SS_RM_SHARE_KAPI;
        g.kapiDevice = h.kapiDevice; g.kapiMemory = vm->fRmHandle; g.target = p->hClient; g.status = NVRM_SS_OFF;
        IOService *nvrm = nvAccelNVRM();
        const OSSymbol *sym = OSSymbol::withCStringNoCopy(NVRM_SS_FN_RM);
        if (nvrm && sym && nvrm->callPlatformFunction(sym, false, &g, nullptr, nullptr, nullptr) == kIOReturnSuccess) {}
        if (sym) sym->release();
        p->status = g.status; p->hSrcClient = g.hClient; p->hSrcMemory = g.hObject; p->size = vm->fBytes;
    }
    if (p->status == 0) gNVSVOk++; else gNVSVRefused++;
    if (gNVSVOk + gNVSVRefused <= 8 || ((gNVSVOk + gNVSVRefused) & 1023) == 0)
        ALOG("surfvram: surface %u plane %u -> cache %p res %p vidmem %p (%llu B) -> client %#x mem %#x status %#x (ok %u, refused %u)",
             p->surfaceID, p->plane, cache, res, vm, vm ? vm->fBytes : 0ull, p->hSrcClient, p->hSrcMemory, p->status, gNVSVOk, gNVSVRefused);
    if (cache) ((OSObject *)cache)->release();
    nvFamUnlock(a);
    ((OSObject *)surf)->release();
    return kIOReturnSuccess;
}

#include <mach/mach_time.h>
static IOLock *volatile gNVSVStageLock;
static IOBufferMemoryDescriptor *gNVSVStageBuf;
static unsigned gNVSVStaged, gNVSVStageNoBuf, gNVSVStageBackoff;
static IOLock *nvSVStageLock(void)
{
    if (!gNVSVStageLock) {
        IOLock *l = IOLockAlloc();
        if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gNVSVStageLock)) IOLockFree(l);
    }
    return gNVSVStageLock;
}
static IOBufferMemoryDescriptor *nvSVStage(unsigned long long len)
{
    if (gNVSVStageBuf && gNVSVStageBuf->getLength() >= len) return gNVSVStageBuf;
    if (len > (64ull << 20) || gNVSVStageBackoff) { if (gNVSVStageBackoff) gNVSVStageBackoff--; return nullptr; }
    const unsigned long long want = (len + 0xFFFFFull) & ~0xFFFFFull;
    IOBufferMemoryDescriptor *b = IOBufferMemoryDescriptor::withOptions(kIODirectionInOut | kIOMemoryPhysicallyContiguous,
                                                                      (vm_size_t)want, PAGE_SIZE);
    if (b && b->prepare() != kIOReturnSuccess) { b->release(); b = nullptr; }
    if (!b) {
        gNVSVStageNoBuf++; gNVSVStageBackoff = 1024;
        ALOG("surfvram pageoff: no %llu B physically contiguous staging buffer (miss %u) -- per-page copies for the next 1024", want, gNVSVStageNoBuf);
        return nullptr;
    }
    if (gNVSVStageBuf) { gNVSVStageBuf->complete(); gNVSVStageBuf->release(); }
    gNVSVStageBuf = b;
    ALOG("surfvram pageoff: staging buffer %llu B, physically contiguous", want);
    return b;
}

void NVResource::pageoff(IOAccelEvent *ev, bool a1, bool *out, unsigned long long a3)
{
    volatile unsigned char *r = (volatile unsigned char *)this;
    void *cache = *(void *volatile *)(r + 0xe0);
    NVVidMemory *vm = nvres_vidmem(this);
    struct NVRMRmHandles h; nvSVZero(&h, sizeof h);
    void *surf = (r[0x14] == 0xc0 && cache) ? *(void *volatile *)((unsigned char *)cache + 0x10) : nullptr;
    if (nvSVDiag()) {
        volatile unsigned short *vd = *(unsigned short *volatile *)(r + 0x30);
        ALOG("SVDIAG pageoff surface %u type 0x%x vm %d rm %d scanout %d valid0 %#x valid6 %#x", surf ? _ZNK9IOSurface12getSurfaceIDEv(surf) : 0u,
             (unsigned)r[0x14], vm ? 1 : 0, (vm && vm->fRmHandle) ? 1 : 0, vm ? (int)vm->fScanout : -1, vd ? vd[0] : 0xffff, vd ? vd[6] : 0xffff);
    }
    if (!surf || !vm || !vm->fRmHandle || vm->fScanout || !vm->fBytes || !nvAccelRmHandles(&h)) {
        IOAccelResource2::pageoff(ev, a1, out, a3);
        return;
    }
    // a CPU lock that arrives while WindowServer's GPU is still writing this surface waits for that write first, as a
    // normal IOSurfaceLock does on Apple's drivers (the commit marked it pending; see nvmtl_ws_mark_pending)
    nvSurfWaitReady(_ZNK9IOSurface12getSurfaceIDEv(surf));
    IOMemoryDescriptor *md = (IOMemoryDescriptor *)_ZNK9IOSurface19getMemoryDescriptorEv(surf);
    if (!md || md->prepare(kIODirectionNone) != kIOReturnSuccess) {
        gNVSVPageoffFail++;
        ALOG("surfvram pageoff: res %p surface pages could not be wired (md %p) -- family pageoff instead", this, md);
        IOAccelResource2::pageoff(ev, a1, out, a3);
        return;
    }
    bool mayUnwire = true;
    unsigned long long len = md->getLength();
    if (len > vm->fBytes) len = vm->fBytes;
    unsigned long long pages = (len + 4095) >> 12;
    bool ok = false; unsigned st = NVRM_SS_OFF; unsigned long long usec = 0, cpuUs = 0;
    bool staged = false;
    if (IOLock *lk = nvSVStageLock()) {
        IOLockLock(lk);
        IOBufferMemoryDescriptor *sb = nvSVStage(len);
        IOByteCount sl = 0;
        addr64_t sp = sb ? sb->getPhysicalSegment(0, &sl, kIOMemoryMapperNone) : 0;
        unsigned long long *spa = (sp && sl >= len && pages) ? (unsigned long long *)IOMalloc(pages * sizeof *spa) : nullptr;
        if (spa) {
            for (unsigned long long k = 0; k < pages; k++) spa[k] = sp + k * 4096;
            struct NVRMSurfPageoff q; nvSVZero(&q, sizeof q);
            q.version = NVRM_SS_RM_VERSION; q.status = NVRM_SS_OFF; q.kapiDevice = h.kapiDevice; q.kapiMemory = vm->fRmHandle;
            q.pages = spa; q.pageCount = pages; q.length = len;
            IOService *nvrm = nvAccelNVRM();
            const OSSymbol *sym = OSSymbol::withCStringNoCopy(NVRM_SS_FN_PAGEOFF);
            if (nvrm && sym) nvrm->callPlatformFunction(sym, false, &q, nullptr, nullptr, nullptr);
            if (sym) sym->release();
            st = q.status; usec = q.usec;
            if (st == 0) {
                const uint64_t t0 = mach_absolute_time();
                const IOByteCount w = md->writeBytes(0, sb->getBytesNoCopy(), (IOByteCount)len);
                cpuUs = (mach_absolute_time() - t0) / 1000;
                ok = (w == (IOByteCount)len);
                if (!ok) st = NVRM_SS_TOO_SMALL;
                else gNVSVStaged++;
            } else if (st == 0x65u) {
                ALOG("surfvram pageoff: CE copy TIMED OUT into the staging buffer -- abandoning it (%llu B)", (unsigned long long)sb->getLength());
                gNVSVStageBuf = nullptr;
            }
            staged = true;
            IOFree(spa, pages * sizeof *spa);
        }
        IOLockUnlock(lk);
    }
    unsigned long long *pa = (!staged && pages) ? (unsigned long long *)IOMalloc(pages * sizeof *pa) : nullptr;
    if (pa) {
        unsigned long long i = 0;
        for (IOByteCount off = 0; i < pages; ) {
            IOByteCount seglen = 0;
            addr64_t phys = md->getPhysicalSegment(off, &seglen, kIOMemoryMapperNone);
            if (!phys || !seglen) break;
            for (IOByteCount k = 0; k < seglen && i < pages; k += 4096, off += 4096) pa[i++] = phys + k;
        }
        if (i == pages) {
            struct NVRMSurfPageoff q; nvSVZero(&q, sizeof q);
            q.version = NVRM_SS_RM_VERSION; q.status = NVRM_SS_OFF; q.kapiDevice = h.kapiDevice; q.kapiMemory = vm->fRmHandle;
            q.pages = pa; q.pageCount = pages; q.length = len;
            IOService *nvrm = nvAccelNVRM();
            const OSSymbol *sym = OSSymbol::withCStringNoCopy(NVRM_SS_FN_PAGEOFF);
            if (nvrm && sym) nvrm->callPlatformFunction(sym, false, &q, nullptr, nullptr, nullptr);
            if (sym) sym->release();
            st = q.status; usec = q.usec; ok = st == 0;
            if (st == 0x65u) mayUnwire = false;
        }
        IOFree(pa, pages * sizeof *pa);
    }
    if (mayUnwire) md->complete(kIODirectionNone);
    else ALOG("surfvram pageoff: res %p CE copy TIMED OUT -- surface pages stay wired (%llu B)", this, len);
    if (ok) {
        nvSVPend(_ZNK9IOSurface12getSurfaceIDEv(surf), 0);
        volatile unsigned short *valid = *(unsigned short *volatile *)(r + 0x30);
        if (valid) valid[0] |= 1;
        gNVSVPageoff++;
    } else gNVSVPageoffFail++;
    if (out) *out = ok;
    if (gNVSVPageoff + gNVSVPageoffFail <= 8 || ((gNVSVPageoff + gNVSVPageoffFail) & 1023) == 0)
        ALOG("surfvram pageoff: res %p %llu B on the copy engine -> %#x in %llu us%s + cpu %llu us (ok %u, failed %u, staged %u)",
             this, len, st, usec, staged ? " (staged)" : " (per page)", cpuUs, gNVSVPageoff, gNVSVPageoffFail, gNVSVStaged);
}

static IOSurface *gIopFlipFront[kNvMaxFB], *gIopFlipPrev[kNvMaxFB];
static bool gIopFlipped[kNvMaxFB];
static unsigned gIopFlipLogs;
static bool nvAccelIopFlipNo(int why) { OSAddAtomic64(1, &gCntIopFlipNo[why & 7]); return false; }
struct NVIopFlipCache { IOSurface *s; NVResource *res; NVVidMemory *vm; void *kmem; unsigned long long bytes; unsigned long long use; };
static NVIopFlipCache gIopFlipCache[8];
static IOSimpleLock *gIopFlipCacheLock;
static unsigned long long gIopFlipCacheTick;
static bool nvAccelIopCacheGet(IOSurface *s, NVResource **res, NVVidMemory **vm, void **kmem, unsigned long long *bytes)
{
    if (!gIopFlipCacheLock) return false;
    bool hit = false;
    IOSimpleLockLock(gIopFlipCacheLock);
    for (unsigned i = 0; i < 8; i++) if (gIopFlipCache[i].s == s) {
        NVVidMemory *v = gIopFlipCache[i].vm;
        if (v && v->fRmHandle == gIopFlipCache[i].kmem && v->fBytes == gIopFlipCache[i].bytes) {
            *res = gIopFlipCache[i].res; *vm = v; *kmem = gIopFlipCache[i].kmem; *bytes = gIopFlipCache[i].bytes;
            gIopFlipCache[i].use = ++gIopFlipCacheTick; hit = true;
        }
        break;
    }
    IOSimpleLockUnlock(gIopFlipCacheLock);
    return hit;
}
static void nvAccelIopCachePut(IOSurface *s, NVResource *res, NVVidMemory *vm, void *kmem, unsigned long long bytes)
{
    if (!gIopFlipCacheLock) { IOSimpleLock *l = IOSimpleLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gIopFlipCacheLock)) IOSimpleLockFree(l); }
    if (!gIopFlipCacheLock) return;
    IOSurface *drop = nullptr;
    ((OSObject *)s)->retain();
    IOSimpleLockLock(gIopFlipCacheLock);
    unsigned k = 0;
    for (unsigned i = 0; i < 8; i++) {
        if (gIopFlipCache[i].s == s) { k = i; break; }
        if (!gIopFlipCache[i].s) { k = i; break; }
        if (gIopFlipCache[i].use < gIopFlipCache[k].use) k = i;
    }
    drop = gIopFlipCache[k].s;
    gIopFlipCache[k].s = s; gIopFlipCache[k].res = res; gIopFlipCache[k].vm = vm; gIopFlipCache[k].kmem = kmem;
    gIopFlipCache[k].bytes = bytes; gIopFlipCache[k].use = ++gIopFlipCacheTick;
    IOSimpleLockUnlock(gIopFlipCacheLock);
    if (drop) ((OSObject *)drop)->release();
}
extern "C" {
void _ZN18IOAccelDisplayPipe26signalTransactionInterruptEPv(void *pipe, void *arg);
struct thread_call *thread_call_allocate(void (*func)(void *, void *), void *param0);
int thread_call_enter(struct thread_call *call);
}
// next/nextF: one frame WindowServer presented while the previous flip was still in flight past the bound, taken by
// the worker as soon as that flip lands (guarded by gIopAsLock, like busy's clearing).
struct NVIopAsync { void *pipe; IOService *fb; IOSurface *s; struct NVRMFlipRequest f; volatile SInt32 busy; struct thread_call *call;
                    IOSurface *next; struct NVRMFlipRequest nextF; };
static NVIopAsync gIopAs[kNvMaxFB];
static SInt32 gIopAsyncRefuseRun;
// WindowServer's next present waits here while the previous asynchronous flip is still on its way to the panel. It
// waited in IOSleep(1) steps, each overshooting by a millisecond or more - a large slice of a 6.9 ms frame at 144 Hz,
// where the desktop then ran near half the panel rate. The flip's worker wakes the waiter when it finishes; the busy
// flag is still re-read at least every 250 us. The bound is one refresh period and a quarter, published by the
// framebuffer from its mode (NVRMFlipWaitUs): a flip in flight lands at the next vblank, so a wait past that only
// holds WindowServer's thread; the frame is dropped instead and the next one follows the flip.
static IOLock *gIopAsLock;
static uint64_t nvAccelFlipWaitUs(IOService *fb)
{
    // A retained copy: a mode switch republishes the property, which releases the number getProperty would return.
    OSObject *o = fb ? fb->copyProperty("NVRMFlipWaitUs") : nullptr;
    OSNumber *n = OSDynamicCast(OSNumber, o);
    const uint64_t us = n ? n->unsigned64BitValue() : 0;
    if (o) o->release();
    return us ? us : 50000;   // before the framebuffer has a mode, the old 50 ms
}
// What the framebuffer's answer to a flip means for the frame: on the panel, kept (busy: the flip before it is still
// landing, the next present follows it), or refused (copied, and three in a row turn the asynchronous swap off).
enum { kNvFlipShown = 0, kNvFlipKept = 1, kNvFlipRefused = 2 };
static int nvAccelFlipOutcome(IOReturn rr)
{
    return rr == kIOReturnSuccess ? kNvFlipShown : rr == kIOReturnBusy ? kNvFlipKept : kNvFlipRefused;
}
static bool nvAccelIopAsyncBusy(const void *pipe)
{
    for (unsigned h = 0; h < kNvMaxFB; h++)
        if (gIopAs[h].pipe == pipe && __atomic_load_n(&gIopAs[h].busy, __ATOMIC_ACQUIRE)) return true;
    return false;
}
static void nvAccelIopAsyncRun(void *p0, void *)
{
    NVIopAsync *e = (NVIopAsync *)p0;
    const unsigned head = (unsigned)(e - gIopAs);
    IOSurface *s = e->s; e->s = nullptr;
  again:
    nvSurfWaitReady(s->getSurfaceID());   // WindowServer did not wait for this composite; the flip does, off its thread
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("nvFlipToSurfacePure");
    IOReturn rr = sym ? e->fb->callPlatformFunction(sym, false, &e->f, nullptr, nullptr, nullptr) : kIOReturnNoMemory;
    if (sym) sym->release();
    const int outcome = nvAccelFlipOutcome(rr);
    if (outcome == kNvFlipShown) {
        gIopAsyncRefuseRun = 0;
        if (gIopFlipPrev[head]) ((OSObject *)gIopFlipPrev[head])->release();
        gIopFlipPrev[head] = gIopFlipFront[head]; gIopFlipFront[head] = s; gIopFlipped[head] = true;
        const SInt64 n = OSAddAtomic64(1, &gCntIopFlip); OSAddAtomic64(1, &gCntIopAsync);
        if (n < 4 || n == 600 || (n & 0xffff) == 0)
            ALOG("iop: ASYNC swap #%lld head %u: surface 0x%x %ux%u pitch %u scanned out of its own VRAM (flipResult %d)",
                 (long long)n + 1, head, s->getSurfaceID(), e->f.width, e->f.height, e->f.pitch, e->f.flipResult);
    } else if (outcome == kNvFlipKept) {
        OSAddAtomic64(1, &gCntIopLate);
        ((OSObject *)s)->release();
    } else {
        OSAddAtomic64(1, &gCntIopAsyncRefused); OSAddAtomic64(1, &gCntIopFlipNo[7]);
        if (gIopFlipLogs < 8) { gIopFlipLogs++; ALOG("iop: async flip REFUSED (0x%x, flipResult %d) head %u -- that frame is not on the panel",
                                                     (unsigned)rr, e->f.flipResult, head); }
        if (++gIopAsyncRefuseRun >= 3 && gIopAsync) {
            gIopAsync = 0;
            ALOG("iop: b89k 3 async refusals in a row -- debug.xeaccel_iop_async=0 (synchronous flip, which copies on refusal)");
        }
        ((OSObject *)s)->release();
    }
    // A frame queued behind this flip follows it at once; otherwise the worker is free and the waiter is woken.
    IOSurface *queued = nullptr;
    if (gIopAsLock) {
        IOLockLock(gIopAsLock);
        queued = e->next; e->next = nullptr;
        if (queued) { for (unsigned i = 0; i < sizeof e->f; i++) ((volatile unsigned char *)&e->f)[i] = ((const volatile unsigned char *)&e->nextF)[i]; }
        else { __atomic_store_n(&e->busy, 0, __ATOMIC_RELEASE); IOLockWakeup(gIopAsLock, (event_t)&e->busy, false); }
        IOLockUnlock(gIopAsLock);
    } else {
        __atomic_store_n(&e->busy, 0, __ATOMIC_RELEASE);
    }
    _ZN18IOAccelDisplayPipe26signalTransactionInterruptEPv(e->pipe, nullptr);
    if (queued) { s = queued; goto again; }
}
static bool nvAccelIopAsyncStart(void *pipe, IOService *fb, unsigned head, IOSurface *s, const struct NVRMFlipRequest *f)
{
    NVIopAsync *e = &gIopAs[head];
    if (!gIopAsLock) { IOLock *l = IOLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void *volatile *)&gIopAsLock)) IOLockFree(l); }
    if (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE)) {
        uint64_t end = 0; clock_interval_to_deadline((uint32_t)nvAccelFlipWaitUs(fb), kMicrosecondScale, &end);
        while (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE) && mach_absolute_time() < end) {
            if (!gIopAsLock) { IOSleep(1); continue; }
            uint64_t next = 0; clock_interval_to_deadline(250, kMicrosecondScale, &next);
            if (next > end) next = end;
            IOLockLock(gIopAsLock);
            if (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE))
                IOLockSleepDeadline(gIopAsLock, (event_t)&e->busy, next, THREAD_UNINT);
            IOLockUnlock(gIopAsLock);
        }
    }
    if (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE) && gIopAsLock) {
        // Still in flight past the bound: this frame is queued for the worker instead of holding WindowServer any
        // longer, replacing an older queued frame (that one is the dropped frame the counter names).
        IOLockLock(gIopAsLock);
        if (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE) && e->pipe == pipe && e->fb == fb) {
            IOSurface *old = e->next;
            ((OSObject *)s)->retain();
            e->next = s;
            for (unsigned i = 0; i < sizeof *f; i++) ((volatile unsigned char *)&e->nextF)[i] = ((const unsigned char *)f)[i];
            IOLockUnlock(gIopAsLock);
            if (old) { OSAddAtomic64(1, &gCntIopAsyncDrop); ((OSObject *)old)->release(); }
            return true;
        }
        IOLockUnlock(gIopAsLock);
    }
    if (__atomic_load_n(&e->busy, __ATOMIC_ACQUIRE)) {
        OSAddAtomic64(1, &gCntIopAsyncDrop);
        return true;
    }
    if (!e->call) e->call = thread_call_allocate(nvAccelIopAsyncRun, e);
    if (!e->call) return false;
    ((OSObject *)s)->retain();
    e->pipe = pipe; e->fb = fb; e->s = s;
    for (unsigned i = 0; i < sizeof *f; i++) ((volatile unsigned char *)&e->f)[i] = ((const unsigned char *)f)[i];
    __atomic_store_n(&e->busy, 1, __ATOMIC_RELEASE);
    thread_call_enter(e->call);
    return true;
}
static bool nvAccelIopFlip(IOService *fb, unsigned head, IOSurface *s, void *pipe)
{
    if (!gIopFlip || !fb || !s || head >= kNvMaxFB) return false;
    // zero-copy scan-out is an NVIDIA display-engine flip; another vendor's panel (NMIntelFB) always takes the copy
    if (!fb->metaCast("NVRMNVDAFramebuffer")) return false;
    NVAccel *a = NVAccel::gAccel;
    if (!a) return nvAccelIopFlipNo(1);
    if (s->getPixelFormat() != 0x42475241u) return nvAccelIopFlipNo(2);
    NVResource *res = nullptr; NVVidMemory *vm = nullptr; void *kmem = nullptr; unsigned long long bytes = 0;
    if (nvAccelIopCacheGet(s, &res, &vm, &kmem, &bytes)) {
        OSAddAtomic64(1, &gCntIopFlipHit);
    } else {
        if (!nvFamLock(a, true)) return nvAccelIopFlipNo(3);
        void *cache = _ZN22IOGraphicsAccelerator223deviceCacheForIOSurfaceEP9IOSurfacej((void *)a, (void *)s, 0);
        OSObject *ctx = cache ? *(OSObject *volatile *)((unsigned char *)cache + 0x20) : nullptr;
        res = OSDynamicCast(NVResource, ctx);
        vm = res ? nvres_vidmem(res) : nullptr;
        kmem = (vm && vm->fRmHandle && vm->fBytes && !vm->fScanout) ? vm->fRmHandle : nullptr;
        bytes = vm ? vm->fBytes : 0;
        if (cache) ((OSObject *)cache)->release();
        nvFamUnlock(a);
        OSAddAtomic64(1, &gCntIopFlipMiss);
        if (kmem) nvAccelIopCachePut(s, res, vm, kmem, bytes);
    }
    volatile unsigned short *valid = res ? *(unsigned short *volatile *)((volatile unsigned char *)res + 0x30) : nullptr;
    const bool vramNewest = valid && (valid[6] & 1u);
    if (!kmem) return nvAccelIopFlipNo(4);
    if (!vramNewest) return nvAccelIopFlipNo(5);
    // Checked against the allocation this flip submits (vm, resolved above and cached), not re-resolved from the
    // resource: this runs outside the family lock, and the record must describe the VRAM that is about to be scanned.
    if (!nvAccelIopVramFlippable(vramNewest, nvAccelPluginWrote(res->fPluginWroteCookie, vm->fAllocationCookie))) {
        const SInt64 n = OSAddAtomic64(1, &gCntIopUnwritten);
        if (n < 4 || (n & 0xfff) == 0)
            ALOG("iop: surface 0x%x: VRAM marked newest but the plugin never wrote it -- copying its system memory instead of flipping (%lld so far)",
                 s->getSurfaceID(), (long long)n + 1);
        return false;
    }
    const unsigned long long W = s->getWidth(), H = s->getHeight(), P = s->getBytesPerRow();
    if (!W || !H || P < 4 * W || H * P > bytes) return nvAccelIopFlipNo(6);
    struct NVRMFlipRequest f; nvSVZero(&f, sizeof f);
    f.version = NVRM_FLIP_ABI_VERSION; f.kapiMemory = kmem; f.allocationCookie = vm->fAllocationCookie; f.width = (unsigned)W; f.height = (unsigned)H; f.pitch = (unsigned)P;
    if (gIopAsync && pipe) return nvAccelIopAsyncStart(pipe, fb, head, s, &f);
    nvSurfWaitReady(s->getSurfaceID());
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("nvFlipToSurfacePure");
    IOReturn rr = sym ? fb->callPlatformFunction(sym, false, &f, nullptr, nullptr, nullptr) : kIOReturnNoMemory;
    if (sym) sym->release();
    if (nvAccelFlipOutcome(rr) == kNvFlipKept) { OSAddAtomic64(1, &gCntIopLate); return true; }   // the frame on the panel stays
    if (rr != kIOReturnSuccess) {
        if (gIopFlipLogs < 8) { gIopFlipLogs++; ALOG("iop: flip REFUSED (0x%x, flipResult %d) head %u %llux%llu pitch %llu -- copying",
                                                     (unsigned)rr, f.flipResult, head, W, H, P); }
        return nvAccelIopFlipNo(7);
    }
    ((OSObject *)s)->retain();
    if (gIopFlipPrev[head]) ((OSObject *)gIopFlipPrev[head])->release();
    gIopFlipPrev[head] = gIopFlipFront[head]; gIopFlipFront[head] = s; gIopFlipped[head] = true;
    const SInt64 n = OSAddAtomic64(1, &gCntIopFlip);
    if (n < 4 || n == 600 || (n & 0xffff) == 0)
        ALOG("iop: zero-copy swap #%lld head %u: surface 0x%x %llux%llu pitch %llu scanned out of its own VRAM (flipResult %d)",
             (long long)n + 1, head, s->getSurfaceID(), W, H, P, f.flipResult);
    return true;
}
static int xeaccel_crc_sysctl SYSCTL_HANDLER_ARGS
{
    unsigned v = 0;
    NVAccel *a = NVAccel::gAccel;
    IOService *fb = a ? a->fFB : nullptr;
    IOService *nub = fb ? fb->getProvider() : nullptr;
    OSNumber *n = nub ? OSDynamicCast(OSNumber, nub->getProperty("nvkms-kapi")) : nullptr;
    struct NvKmsKapiFunctionsTable *k = n ? (struct NvKmsKapiFunctionsTable *)(uintptr_t)n->unsigned64BitValue() : nullptr;
    struct NVRMRmHandles h; nvSVZero(&h, sizeof h);
    if (k && k->getCRC32 && gCrcHead >= 0 && gCrcHead < 8 && nvAccelRmHandles(&h) && h.kapiDevice) {
        struct NvKmsKapiCrcs c; nvSVZero(&c, sizeof c);
        if (k->getCRC32((struct NvKmsKapiDevice *)h.kapiDevice, (NvU32)gCrcHead, &c))
            v = c.compositorCrc32.supported ? c.compositorCrc32.value : (c.outputCrc32.supported ? c.outputCrc32.value : 0);
    }
    int out = (int)v;
    return sysctl_handle_int(oidp, &out, 0, req);
}
static void nvAccelIopHome(IOService *fb, unsigned head)
{
    if (!fb || head >= kNvMaxFB || !gIopFlipped[head] || !fb->metaCast("NVRMNVDAFramebuffer")) return;
    struct NVRMFlipRequest f; nvSVZero(&f, sizeof f);
    f.version = NVRM_FLIP_ABI_VERSION; f.flags = 1u;
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("nvFlipToSurfacePure");
    IOReturn rr = sym ? fb->callPlatformFunction(sym, false, &f, nullptr, nullptr, nullptr) : kIOReturnNoMemory;
    if (sym) sym->release();
    OSAddAtomic64(1, &gCntIopFlipHome);
    // Busy: the flip before HOME is still landing and HOME was not submitted, so the panel is not home yet and the
    // next copied frame tries again. Clearing the flag here left every later copy offscreen behind that flip.
    if (rr == kIOReturnBusy) return;
    if (rr != kIOReturnSuccess && gIopFlipLogs < 8) { gIopFlipLogs++; ALOG("iop: HOME flip refused (0x%x) head %u", (unsigned)rr, head); }
    gIopFlipped[head] = false;
}
static void nvAccelSurfScanoutSync(IOSurface *s)
{
    if (!s || !NVAccel::gAccel || !nvSVPend(_ZNK9IOSurface12getSurfaceIDEv((void *)s), 2)) return;
    NVAccel *a = NVAccel::gAccel;
    if (!nvFamLock(a, true)) {
        if (++gNVSVLockMiss <= 8 || (gNVSVLockMiss & 1023) == 0)
            ALOG("surfvram scanout: accelerator lock busy, surface %u stays pending (misses %u)",
                 _ZNK9IOSurface12getSurfaceIDEv((void *)s), gNVSVLockMiss);
        return;
    }
    void *cache = _ZN22IOGraphicsAccelerator223deviceCacheForIOSurfaceEP9IOSurfacej((void *)a, (void *)s, 0);
    OSObject *ctx = cache ? *(OSObject *volatile *)((unsigned char *)cache + 0x20) : nullptr;
    NVResource *res = OSDynamicCast(NVResource, ctx);
    bool out = false;
    if (res) res->pageoff(nullptr, true, &out, 0);
    if (!out) nvSVPend(_ZNK9IOSurface12getSurfaceIDEv((void *)s), 0);
    if (cache) ((OSObject *)cache)->release();
    nvFamUnlock(a);
}
// True when the surface's system memory holds its newest pixels, after moving them there if the GPU drew them into VRAM.
// Unlike nvAccelSurfScanoutSync it waits a few ms for the accelerator lock and does not clear the pending mark when the
// page-off fails. At most 4 frames in a row are held back per head: a surface that never syncs is copied as before
// rather than freezing the panel.
static unsigned gIopCopyHeld[kNvMaxFB];
static bool nvAccelSurfCopyReady(IOSurface *s, unsigned head)
{
    NVAccel *a = NVAccel::gAccel;
    if (!s || !a) return true;
    const unsigned id = _ZNK9IOSurface12getSurfaceIDEv((void *)s);
    bool ready = !nvSVPend(id, 2);
    if (!ready) {
        bool locked = false;
        for (unsigned i = 0; i < 8 && !(locked = nvFamLock(a, true)); i++) IOSleep(1);
        if (locked) {
            void *cache = _ZN22IOGraphicsAccelerator223deviceCacheForIOSurfaceEP9IOSurfacej((void *)a, (void *)s, 0);
            OSObject *ctx = cache ? *(OSObject *volatile *)((unsigned char *)cache + 0x20) : nullptr;
            NVResource *res = OSDynamicCast(NVResource, ctx);
            volatile unsigned short *valid = res ? *(unsigned short *volatile *)((volatile unsigned char *)res + 0x30) : nullptr;
            if (!res || !valid || (valid[0] & 1u)) ready = true;
            else if (!nvAccelIopCopyNeedsPageoff(false, nvAccelResPluginWrote(res))) { ready = true; OSAddAtomic64(1, &gCntIopCopyUnwritten); }
            else { bool out = false; res->pageoff(nullptr, true, &out, 0); ready = out || (valid[0] & 1u); }
            if (ready) nvSVPend(id, 0);
            if (cache) ((OSObject *)cache)->release();
            nvFamUnlock(a);
        }
    }
    if (head >= kNvMaxFB) return true;
    if (ready) { gIopCopyHeld[head] = 0; return true; }
    if (++gIopCopyHeld[head] > 4) { gIopCopyHeld[head] = 0; return true; }
    OSAddAtomic64(1, &gCntIopCopySkip);
    return false;
}

static unsigned nvVaAllocLogged, nvVaMapLogged;

static unsigned long long nvAccelGpuVaAlloc(IOAccelMemoryMap *map,
                                            unsigned long long len, unsigned long long align)
{
    NVMemoryMap *mm = OSDynamicCast(NVMemoryMap, map);
    if (!mm || !len) return 0;
    if (mm->fGpuVa) return mm->fGpuVa;
#ifdef NMX_XEGFX
    {
        if (!gXeVaLock) gXeVaLock = IOLockAlloc();
        if (!gXeVaLock) return 0;
        IOLockLock(gXeVaLock);
        if (!gXeVa) gXeVa = IORangeAllocator::withRange(0x10000000000ull, 0, 0, IORangeAllocator::kLocking);
        IORangeScalar va = 0;
        const unsigned long long a = align > 4096 ? align : 4096, l = (len + 4095) & ~4095ull;
        bool ok = gXeVa && gXeVa->allocate(l, &va, a);
        IOLockUnlock(gXeVaLock);
        if (!ok) return 0;
        mm->fHVirt = 1; mm->fGpuVa = 0x100000000ull + va; mm->fVaLen = l;
        return mm->fGpuVa;
    }
#endif

    struct NVRMRmHandles h;
    if (!nvAccelRmHandles(&h)) return 0;

    struct NVRMGpuVaRequest g;
    nvAccelZero(&g, sizeof g);
    g.version = NVRM_GPUVA_ABI_VERSION;
    g.kapiDevice = h.kapiDevice;
    g.size = len; g.align = align;
    if (nvAccelGpuVaCall(NVRM_GPUVA_FN_ALLOC, &g) != kIOReturnSuccess || !g.gpuva) {
        if (nvVaAllocLogged < 8) { nvVaAllocLogged++;
            ALOG("gpuVaAlloc: RM refused %llu bytes (align %llu) -> status 0x%x", len, align, g.status); }
        return 0;
    }
    mm->fHVirt = g.hVirt; mm->fGpuVa = g.gpuva; mm->fVaLen = len;
    if (nvVaAllocLogged < 8) { nvVaAllocLogged++;
        ALOG("gpuVaAlloc: %llu bytes -> gpuVA 0x%llx (hVirt 0x%x)", len, g.gpuva, g.hVirt); }
    return g.gpuva;
}

static void nvAccelGpuVaFree(IOAccelMemoryMap *map)
{
    NVMemoryMap *mm = OSDynamicCast(NVMemoryMap, map);
    if (!mm || !mm->fHVirt) return;
#ifdef NMX_XEGFX
    if (gXeVa && mm->fGpuVa) gXeVa->deallocate(mm->fGpuVa - 0x100000000ull, mm->fVaLen);
    OSAddAtomic64(1, &gCntMapFree);
    mm->fHVirt = 0; mm->fGpuVa = 0; mm->fVaLen = 0; mm->fMapped = false;
    return;
#endif
    struct NVRMRmHandles h;
    if (!nvAccelRmHandles(&h)) return;
    struct NVRMGpuVaRequest g;
    nvAccelZero(&g, sizeof g);
    g.version = NVRM_GPUVA_ABI_VERSION;
    g.kapiDevice = h.kapiDevice;
    g.hVirt = mm->fHVirt; g.hMemory = mm->fMapped ? mm->fHRmMemory : 0; g.size = mm->fVaLen;
    g.gpuva = mm->fGpuVa;
    nvAccelGpuVaCall(NVRM_GPUVA_FN_FREE, &g);
    OSAddAtomic64(1, &gCntMapFree);
    mm->fHVirt = 0; mm->fGpuVa = 0; mm->fVaLen = 0; mm->fMapped = false;
}

bool NVMemoryMap::commitIntoGPUPageTable()
{
    if (fMapped) return true;
#ifdef NMX_XEGFX
    // no GPU page table to fill: ANV renders through its own GEM objects, these addresses are bookkeeping only
    fMapped = true; OSAddAtomic64(1, &gCntMapCommit);
    return true;
#endif
    NVVidMemory *vm = OSDynamicCast(NVVidMemory, fMem);
    void *kapiMem = vm ? vm->fRmHandle : nullptr;
    unsigned long long len = fVaLen ? fVaLen : getLength();
    if (!fHVirt || !kapiMem || !len) {
        if (fCommits < 8) { fCommits++;
            ALOG("MM commit: NOT MAPPED -- hVirt 0x%x kapiMem %p len %llu (mem %p%s)",
                 fHVirt, kapiMem, len, fMem, vm ? "" : ", not an NVVidMemory"); }
        return false;
    }
    struct NVRMRmHandles h;
    if (!nvAccelRmHandles(&h)) return false;
    struct NVRMGpuVaRequest g;
    nvAccelZero(&g, sizeof g);
    g.version = NVRM_GPUVA_ABI_VERSION;
    g.kapiDevice = h.kapiDevice; g.kapiMemory = kapiMem;
    g.hVirt = fHVirt; g.size = len;
    g.isVidmem = 1;
    if (nvAccelGpuVaCall(NVRM_GPUVA_FN_MAP, &g) != kIOReturnSuccess) {
        if (fCommits < 8) { fCommits++;
            ALOG("MM commit: MAP_MEMORY_DMA refused gpuVA 0x%llx len %llu -> status 0x%x",
                 fGpuVa, len, g.status); }
        return false;
    }
    fHRmMemory = g.hMemory; fMapped = true;
    OSAddAtomic64(1, &gCntMapCommit);
    if (g.gpuva) fGpuVa = g.gpuva;
    if (fCommits < 8) { fCommits++;
        ALOG("MM commit: MAPPED gpuVA 0x%llx len %llu <- hMem 0x%x  *** the GPU can reach these bytes ***",
             fGpuVa, len, g.hMemory); }
    return true;
}

void NVMemoryMap::releaseFromGPUPageTable()
{
    if (!fMapped || !fHVirt) return;
#ifdef NMX_XEGFX
    fMapped = false; OSAddAtomic64(1, &gCntMapRelease);
    return;
#endif
    struct NVRMRmHandles h;
    if (!nvAccelRmHandles(&h)) return;
    struct NVRMGpuVaRequest g;
    nvAccelZero(&g, sizeof g);
    g.version = NVRM_GPUVA_ABI_VERSION;
    g.kapiDevice = h.kapiDevice;
    g.hVirt = fHVirt; g.hMemory = fHRmMemory; g.size = fVaLen;
    g.gpuva = fGpuVa;
    g.flags = NVRM_GPUVA_FLAG_UNMAP_ONLY;
    nvAccelGpuVaCall(NVRM_GPUVA_FN_FREE, &g);
    fMapped = false;
    OSAddAtomic64(1, &gCntMapRelease);
}

static void nvAccelWriteStamp(int index, unsigned int value)
{
    NVAccel *a = NVAccel::gAccel;
    if (!a || !a->fStamps || index < 0 || index >= 4096) return;
    volatile unsigned int *base = (volatile unsigned int *)a->fStamps->getBytesNoCopy();
    if (!base) return;
    base[index] = value;
}

static unsigned nvFrontSamples, nvFrontFlips;
static unsigned nvFrontLastSum;
static void nvAccelSampleFront(NVVidMemory *vm, unsigned w, unsigned h, unsigned pitch)
{
    if (!vm || !vm->fKva || !pitch || !w || !h) return;
#define NVFRONT_EVERY 10u
    if (++nvFrontFlips % NVFRONT_EVERY) return;
    if (nvFrontSamples >= 40) return;
    nvFrontSamples++;
    const volatile unsigned int *px = (const volatile unsigned int *)vm->fKva;
    const unsigned ppr = pitch / 4;
    unsigned n = 0, nonzero = 0, sum = 0;
    for (unsigned y = 0; y < h; y += 8)
        for (unsigned x = 0; x < w; x += 8) {
            unsigned v = px[y * ppr + x];
            sum = sum * 33u + v; if (v) nonzero++; n++;
        }
    const unsigned p1 = (w > 100  && h > 100)  ? px[100  * ppr + 100]  : 0u;
    const unsigned p2 = (w > 960  && h > 540)  ? px[540  * ppr + 960]  : 0u;
    const unsigned p3 = (w > 1800 && h > 1000) ? px[1000 * ppr + 1800] : 0u;
    const bool moved = (nvFrontSamples > 1) && (sum != nvFrontLastSum);
    ALOG("FRONT SURFACE sample %u: sum 0x%08x %s nonzero %u/%u "
         "px(100,100)=0x%08x px(960,540)=0x%08x px(1800,1000)=0x%08x %ux%u pitch %u",
         nvFrontSamples, sum,
         moved ? "*** MOVED -- A LIVE WRITER IS PAINTING THE SCANNED-OUT SURFACE ***"
               : (nvFrontSamples > 1 ? "(UNCHANGED since last sample -- frozen, not proof of a picture)"
                                     : "(first sample -- motion is the proof, wait for the next)"),
         nonzero, n, p1, p2, p3, w, h, pitch);
    nvFrontLastSum = sum;
}

static unsigned nvSwapProbes;
static void nvAccelResStats(IOAccelResource2 *res, const char *tag)
{
    if (!res) { ALOG("  swap %s: (null)", tag); return; }
    NVVidMemory *vm = nvres_vidmem(res);
    const unsigned char *r = (const unsigned char *)res;
    const unsigned w     = *(const volatile unsigned short *)(r + 0xb0);
    const unsigned h     = *(const volatile unsigned short *)(r + 0xb2);
    const unsigned pitch = *(const volatile unsigned int   *)(r + 0xb8);
    if (!vm || !vm->fKva || !pitch || !w || !h) {
        ALOG("  swap %s: %ux%u pitch %u vm %p kva %p scanout %d -- NOT SAMPLEABLE",
             tag, w, h, pitch, vm, vm ? vm->fKva : nullptr, vm ? (int)vm->fScanout : -1);
        return;
    }
    const volatile unsigned int *px = (const volatile unsigned int *)vm->fKva;
    const unsigned ppr = pitch / 4;
    unsigned n = 0, nonzero = 0, sum = 0;
    for (unsigned y = 0; y < h; y += 8)
        for (unsigned x = 0; x < w; x += 8) {
            unsigned v = px[y * ppr + x];
            sum = sum * 33u + v; if (v) nonzero++; n++;
        }
    ALOG("  swap %s: %ux%u pitch %u scanout %d  sum 0x%08x  nonzero %u/%u  %s",
         tag, w, h, pitch, (int)vm->fScanout, sum, nonzero, n,
         nonzero ? "*** HAS CONTENT -- THIS IS THE SOURCE ***" : "(empty)");
}
bool nvAccelResHasContent(IOAccelResource2 *res)
{
    if (!res) return false;
    NVVidMemory *vm = nvres_vidmem(res);
    if (!vm || !vm->fKva) return false;
    const unsigned char *r = (const unsigned char *)res;
    const unsigned w     = *(const volatile unsigned short *)(r + 0xb0);
    const unsigned h     = *(const volatile unsigned short *)(r + 0xb2);
    const unsigned pitch = *(const volatile unsigned int   *)(r + 0xb8);
    if (!w || !h || pitch < 4) return false;
    const volatile unsigned int *px = (const volatile unsigned int *)vm->fKva;
    const unsigned ppr = pitch / 4;
    for (unsigned iy = 1; iy <= 4; iy++)
        for (unsigned ix = 1; ix <= 4; ix++) {
            const unsigned x = (w * ix) / 5, y = (h * iy) / 5;
            if (x < w && y < h && px[y * ppr + x]) return true;
        }
    return false;
}

void nvAccelSwapProbe(IOAccelResource2 *a1, IOAccelResource2 *a2)
{
    if (nvSwapProbes >= 6) return;
    nvSwapProbes++;
    ALOG("SWAP PROBE %u -- which argument holds the composited frame?", nvSwapProbes);
    nvAccelResStats(a1, "a1");
    nvAccelResStats(a2, "a2");
}

static unsigned nvFlipWhy = 0;
#define NVFLIPWHY(...) do { if (nvFlipWhy < 20) { nvFlipWhy++; ALOG(__VA_ARGS__); } } while (0)

#define NVSCANOUT_COPY_MAX 120
static unsigned nvScanoutCopies = 0;
#ifdef NMX_XEGFX
// over XeGfx this copy is how WindowServer's frames reach the panel (N-254), not a bring-up probe: no cap, counted
static SInt64 gCntScanoutCopies;
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_scanout_copies, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntScanoutCopies,
            "composited frames copied onto the boot framebuffer by the swap path");
// the copy runs on ws_main_thread, so its cost is WindowServer's frame time: last, max, total in us, and self-copies skipped
static SInt64 gScanoutLastUs, gScanoutMaxUs, gScanoutSumUs, gCntScanoutSelf;
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_scanout_last_us, CTLFLAG_RD | CTLFLAG_LOCKED, &gScanoutLastUs, "last scanout copy, us");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_scanout_max_us, CTLFLAG_RD | CTLFLAG_LOCKED, &gScanoutMaxUs, "slowest scanout copy, us");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_scanout_sum_us, CTLFLAG_RD | CTLFLAG_LOCKED, &gScanoutSumUs, "all scanout copies, us");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_scanout_self, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntScanoutSelf,
            "swaps whose source was the scanout itself (copy skipped)");
// how far CoreDisplay gets with the display pipe (thanhnndev: it submits transactions only after AGDC 0x2001 is accepted)
SInt64 gCntPipeInit, gCntPipeValidate, gCntPipeComplete, gCntPipePerform;
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_pipe_init, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntPipeInit, "NVDisplayPipe::initFramebufferResource calls");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_pipe_validate, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntPipeValidate, "validateTransaction calls");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_pipe_complete, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntPipeComplete, "isTransactionComplete calls");
SYSCTL_QUAD(_debug, OID_AUTO, xeaccel_pipe_perform, CTLFLAG_RD | CTLFLAG_LOCKED, &gCntPipePerform, "performTransaction calls");
#endif
#ifdef NMX_XEGFX
// Every 5 s the counters go to XeGfx's NVRAM trace (xegfx-accel) when they changed: N-258 and N-260 froze with the
// unified log lost, so the last line in NVRAM dates the freeze against the frames WindowServer had sent
static struct thread_call *gXeTraceCall;
static IOService *gXeResident;
static void nvXeTraceFire(void *, void *)
{
    static char last[96];
    char b[96];
    snprintf(b, sizeof(b), "copies %lld pipe %lld/%lld/%lld/%lld iop4 %lld vm %lld", (long long)gCntScanoutCopies,
             (long long)gCntPipeInit, (long long)gCntPipeValidate, (long long)gCntPipeComplete, (long long)gCntPipePerform,
             (long long)gCntIopOkHead[4], (long long)gCntVmAlloc);
    if (strcmp(b, last) != 0) {
        if (!gXeResident)
            if (OSDictionary *m = IOService::serviceMatching("XeGfxResident")) {
                gXeResident = IOService::copyMatchingService(m);   // kept for the boot: the accelerator never unloads
                m->release();
            }
        if (gXeResident) {
            const OSSymbol *fn = OSSymbol::withCStringNoCopy("xgTrace");
            if (fn && gXeResident->callPlatformFunction(fn, false, b, nullptr, nullptr, nullptr) == kIOReturnSuccess)
                strlcpy(last, b, sizeof(last));
            if (fn) fn->release();
        }
    }
    uint64_t dl;
    clock_interval_to_deadline(5, 1000000000u, &dl);
    thread_call_enter_delayed(gXeTraceCall, dl);
}
static void nvXeTraceStart(void)
{
    if (gXeTraceCall) return;
    gXeTraceCall = thread_call_allocate(&nvXeTraceFire, nullptr);
    if (gXeTraceCall) nvXeTraceFire(nullptr, nullptr);
}
#endif

static bool nvAccelCopyToScanout(IOAccelResource2 *res)
{
#ifndef NMX_XEGFX
    if (nvScanoutCopies >= NVSCANOUT_COPY_MAX) return false;
#endif
    if (!res) return false;
    NVAccel *a = NVAccel::gAccel;
    if (!a || !a->fFB) { NVFLIPWHY("copyToScanout: no accelerator/framebuffer"); return false; }
    if (gNvHeadsPiped & (gNvHeadsPiped - 1)) { NVFLIPWHY("copyToScanout: refused -- heads piped 0x%x, no way to tell whose frame this is", gNvHeadsPiped); return false; }
    NVVidMemory *vm = nvres_vidmem(res);
    if (!vm || !vm->fKva) { NVFLIPWHY("copyToScanout: source has no kva"); return false; }

    const unsigned char *rr = (const unsigned char *)res;
    const unsigned w     = *(const volatile unsigned short *)(rr + 0xb0);
    const unsigned h     = *(const volatile unsigned short *)(rr + 0xb2);
    const unsigned pitch = *(const volatile unsigned int   *)(rr + 0xb8);
    if (!w || !h || pitch < 4) { NVFLIPWHY("copyToScanout: source geometry %ux%u pitch %u", w, h, pitch); return false; }

    struct NVRMVramRequest q;
    for (unsigned i = 0; i < sizeof q; i++) ((volatile unsigned char *)&q)[i] = 0;
    q.version = NVRM_VRAM_ABI_VERSION;
    IOReturn ret = a->askFramebufferForScanout(&q);
    if (ret != kIOReturnSuccess || !q.kva || !q.pitch) {
        NVFLIPWHY("copyToScanout: framebuffer would not describe its scanout (0x%x kva %p pitch %u)",
                  (unsigned)ret, q.kva, q.pitch);
        return false;
    }

#ifdef NMX_XEGFX
    // a swap with an empty a2 names the scanout itself (a1): copying it onto itself reads 16 MB of write-combined
    // memory, ~0.8 s on ws_main_thread every other swap (N-255..N-280), and changes nothing on the panel
    if (vm->fScanout || (const void *)vm->fKva == (const void *)q.kva) {
        OSAddAtomic64(1, &gCntScanoutSelf);
        return true;
    }
    const uint64_t t0 = mach_absolute_time();
#endif
    const unsigned rows = (h < q.height) ? h : q.height;
    const unsigned rowb = ((pitch < q.pitch) ? pitch : q.pitch) & ~3u;
    const unsigned words = rowb / 4;
    const unsigned spr = pitch / 4, dpr = q.pitch / 4;
    const volatile unsigned int *s = (const volatile unsigned int *)vm->fKva;
    volatile unsigned int *d = (volatile unsigned int *)q.kva;
    for (unsigned y = 0; y < rows; y++) {
        const volatile unsigned int *sp = s + (unsigned long)y * spr;
        volatile unsigned int *dp = d + (unsigned long)y * dpr;
        for (unsigned x = 0; x < words; x++) dp[x] = sp[x];
    }
    nvScanoutCopies++;
#ifdef NMX_XEGFX
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
    const SInt64 us = (SInt64)(ns / 1000);
    gScanoutLastUs = us;
    if (us > gScanoutMaxUs) gScanoutMaxUs = us;
    OSAddAtomic64(us, &gScanoutSumUs);
    OSAddAtomic64(1, &gCntScanoutCopies);
    if (nvScanoutCopies <= 3)
#else
    if (nvScanoutCopies <= 3 || nvScanoutCopies == NVSCANOUT_COPY_MAX)
#endif
        ALOG("*** COPIED THE COMPOSITED FRAME ONTO THE PANEL *** #%u: %ux%u, %u rows x %u bytes, "
             "src kva %p pitch %u -> scanout kva %p phys 0x%llx pitch %u%s",
             nvScanoutCopies, w, h, rows, rowb, vm->fKva, pitch, q.kva,
             (unsigned long long)q.phys, q.pitch,
             nvScanoutCopies == NVSCANOUT_COPY_MAX ? "  [CAP REACHED -- stopping, panel keeps this frame]" : "");
    return true;
}

static bool nvAccelFlipTo(IOAccelResource2 *res)
{
    if (!res) { NVFLIPWHY("nvAccelFlipTo: no resource"); return false; }
    NVAccel *a = NVAccel::gAccel;
    if (!a || !a->fFB) { NVFLIPWHY("nvAccelFlipTo: accel %p fFB %p", a, a ? a->fFB : nullptr); return false; }
    if (gNvHeadsPiped & (gNvHeadsPiped - 1)) { NVFLIPWHY("nvAccelFlipTo: refused -- heads piped 0x%x, no way to tell whose surface this is", gNvHeadsPiped); return false; }
    NVVidMemory *vm = nvres_vidmem(res);
    if (!vm || !vm->fRmHandle) {
        NVFLIPWHY("nvAccelFlipTo: vm %p fRmHandle %p -- the composited surface has no RM memory to flip to",
                  vm, vm ? vm->fRmHandle : nullptr);
        return false;
    }
    if (vm->fScanout) { NVFLIPWHY("nvAccelFlipTo: already the scanout"); return false; }

    const unsigned char *r = (const unsigned char *)res;
    const unsigned w     = *(const volatile unsigned short *)(r + 0xb0);
    const unsigned h     = *(const volatile unsigned short *)(r + 0xb2);
    const unsigned pitch = *(const volatile unsigned int   *)(r + 0xb8);
    if (!w || !h || !pitch) { NVFLIPWHY("nvAccelFlipTo: geometry %ux%u pitch %u", w, h, pitch); return false; }

    struct NVRMFlipRequest f;
    volatile unsigned char *z = (volatile unsigned char *)&f;
    for (unsigned i = 0; i < sizeof f; i++) z[i] = 0;
    f.version = NVRM_FLIP_ABI_VERSION;
    f.kapiMemory = vm->fRmHandle; f.allocationCookie = vm->fAllocationCookie;
    f.width = w; f.height = h; f.pitch = pitch;

    const OSSymbol *sym = OSSymbol::withCStringNoCopy(NVRM_FLIP_FN);
    if (!sym) { NVFLIPWHY("nvAccelFlipTo: OSSymbol allocation failed"); return false; }
    IOReturn rr = a->fFB->callPlatformFunction(sym, false, &f, nullptr, nullptr, nullptr);
    sym->release();
    if (rr != kIOReturnSuccess) {
        NVFLIPWHY("nvAccelFlipTo: framebuffer refused the flip (0x%x, flipResult %d) for %ux%u pitch %u kapiMemory %p",
                  (unsigned)rr, f.flipResult, w, h, pitch, vm->fRmHandle);
        return false;
    }
    NVFLIPWHY("nvAccelFlipTo: *** FLIPPED *** to %ux%u pitch %u kapiMemory %p (flipResult %d)",
              w, h, pitch, vm->fRmHandle, f.flipResult);
    nvAccelSampleFront(vm, w, h, pitch);
    return true;
}

IOReturn NVAccel::callPlatformFunction(const OSSymbol *fn, bool wait, void *p1, void *p2, void *p3, void *p4)
{
    if (fn && p1 && fn->isEqualTo(NVACCEL_SS_FN))
        return nvAccelSurfVram((struct NVRMSurfShareEsc *)p1, (task_t)p2, (unsigned)(uintptr_t)p3);
    return IOService::callPlatformFunction(fn, wait, p1, p2, p3, p4);
}

NM_TAHOE_FWD_DEFS
