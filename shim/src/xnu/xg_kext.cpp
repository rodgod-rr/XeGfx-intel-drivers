/*
 * XeGfx kext entry. The module loads idle on IOResources and does nothing until a stage is asked for:
 *   sysctl debug.xegfx_stage=N runs every stage up to N that has not run yet (1 shim, 2 read-only GPU probe,
 *   3 bus and DMA, 4 drm/i915 SYSINITs and a GT health check, 5 one request on every engine,
 *   6 every engine writes a dword the CPU reads back, 7 set nmxgpu-claimed for the Metal accelerator). debug.xegfx_env sets tunables for the stages (overrides boot-args).
 * Nothing loads it at boot: its one personality waits for the XeGfxArm resource, which _start publishes after a
 * manual `kmutil load -b org.watchthelight.XeGfx`. There is no PCI personality: the shim finds the GPU in the registry. A stage that runs longer than
 * debug.xegfx_wdog seconds panics on purpose, so a stall becomes a panic report and an automatic reboot.
 * <wtl> project: xegfx | author: watchthelight </wtl>
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IONVRAM.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <architecture/i386/pio.h>
#include <kern/thread_call.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <kern/kern_types.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <mach/kmod.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <string.h>
#include "xg_guard.h"
#include "xg_dma.h"
#include "xg_i915.h"
#include "xg_d3.h"
#include "xg_fd.h"
#include "xg_vmap.h"
#include "xg_fbreloc.h"
#include "xg_td.h"
#include "xg_vm_xnu.h"
#include "xg_pgstat.h"
#include "xg_aging.h"
#include "xg_wait.h"
#include "xg_hdmi_boot_poll.h"

/* the FreeBSD side cannot see XNU's headers, so the wait flags it uses are checked here */
static_assert(XG_THREAD_UNINT == THREAD_UNINT && XG_THREAD_ABORTSAFE == THREAD_ABORTSAFE, "XG_THREAD_* flags");
static_assert(XG_THREAD_AWAKENED == THREAD_AWAKENED && XG_THREAD_TIMED_OUT == THREAD_TIMED_OUT &&
    XG_THREAD_INTERRUPTED == THREAD_INTERRUPTED, "XG_THREAD_* results");

extern "C" {
void xg_start_stage(int stage);
int xg_drm_attached(void);
int xg_pci_xnu_start(void *iopcidevice);
void xg_newbus_dump(void);
void xg_unimpl(const char *name) __attribute__((__noreturn__));
kern_return_t _start(kmod_info_t *ki, void *d);
kern_return_t _stop(kmod_info_t *ki, void *d);
KMOD_EXPLICIT_DECL(org.watchthelight.XeGfx, "0.0.32", _start, _stop)
char xg_env[512];
int xg_progress;	/* last breadcrumb a running stage reached; the guard journals it */
extern unsigned int xg_pci_irqs;
extern "C" unsigned int xg_pci_handled;
extern "C" {
struct xg_irqoff { volatile unsigned long long t0; volatile unsigned long pc; volatile int what; };
extern struct xg_irqoff xg_irqoff[64];
extern int xg_spin_panic;
}
static thread_call_t gIrqoffCall;
static volatile UInt32 gIrqoffArmed;
static vm_address_t gKextBase;

/*
 * N-287..N-289 died in XNU's rendezvous timeout: one CPU kept interrupts off for half a second and the report never
 * says which. This runs on a CPU that still answers, every 20 ms, and names the slot first (100 ms).
 */
static void
xg_irqoff_check(thread_call_param_t, thread_call_param_t)
{
	uint64_t now = mach_absolute_time(), ns;

	for (int c = 0; c < 64; c++) {
		uint64_t t0 = xg_irqoff[c].t0;
		if (t0 == 0 || t0 > now)
			continue;
		absolutetime_to_nanoseconds(now - t0, &ns);
		if (ns > 100000000ull && xg_spin_panic)
			panic("xegfx: cpu %d has had interrupts off for %llu ms in %s, pc %#lx (XeGfx base %#lx, offset %#lx)",
			    c, ns / 1000000, xg_irqoff[c].what == 2 ? "the interrupt filter" : "a spin section",
			    xg_irqoff[c].pc, (unsigned long)gKextBase, xg_irqoff[c].pc - (unsigned long)gKextBase);
	}
	uint64_t dl;
	clock_interval_to_deadline(20, NSEC_PER_MSEC, &dl);
	thread_call_enter_delayed(gIrqoffCall, dl);
}
extern int xg_spin_panic;
extern unsigned long long xg_spin_max_us;
extern unsigned int xg_spin_long;
/* the firmware's console image, when pipe A scans it out at probe; i915's stolen allocator starts after it */
unsigned long long xg_boot_fb_phys, xg_boot_fb_size;
}

extern "C" int xg_vblank_set(void (*fn)(void *), void *arg, int on);	/* xkpi/src/i915/xg_vblank.c */

class XeGfxResident : public IOService {
	OSDeclareDefaultStructors(XeGfxResident)
public:
	bool start(IOService *provider) override;
	using IOService::callPlatformFunction;
	IOReturn callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4) override;
};

static XeGfxResident *gResident;
static volatile bool gClaimed;	/* stage 7 ran: nmxgpu-claimed is on the iGPU */
static int gStage;	/* highest stage done */
static int gRunning;	/* stage in progress, 0 when idle */
static int gResult[8];	/* per stage: 0 not run, 1 pass, negative errno-style failure */
static int gWdog = 60;
static thread_call_t gWdogCall;
static thread_call_t gHoldCall;	/* armed around userspace checks: a GPU deadlock there panics too */
static int gHold;
/*
 * NVRAM trace (I-104: a stage 4 hang left no log at all): with xegfx.nvram_trace=1 in debug.xegfx_env, every 250 ms
 * while a stage runs, "xegfx-step" gets the stage, the breadcrumb and the newest console line, synced at once.
 */
static thread_call_t gTraceCall;
static bool gTraceOn;
static char gLast[600];	/* the newest console lines, oldest dropped first */
static unsigned gLastSeq, gTraceSeq;
static char gAccel[96];	/* XeGfxAccel's breadcrumb (xgTrace), NVRAM xegfx-accel */
static unsigned gAccelSeq, gAccelTraceSeq;
static int gTraceProgress;
static void xg_trace_write(void);

/* strstr is not in the public kext KPIs */
/* strstr is not in the public kext KPIs */
static const char *
strstr_kpi(const char *h, const char *n)
{
	size_t l = strlen(n);

	for (; *h; h++)
		if (strncmp(h, n, l) == 0)
			return h;
	return nullptr;
}

static bool
xg_env_has(const char *kv)
{
	size_t n = strlen(kv);

	for (const char *p = xg_env; *p; p++)
		if (strncmp(p, kv, n) == 0)
			return true;
	return false;
}
static IOLock *gStageLock;
static uint64_t gSurfPte;
static bool gPipeLit;	/* pipe A was scanning out at probe time (Hybrid); in Discrete mode the NVIDIA GPU has the panel */
static char gLog[256 * 1024];	/* last 256 KiB of the shim's console output, for sysctl debug.xegfx_log */
static size_t gLogLen;
static IOSimpleLock *gLogLock;
static IOLock *gSnapLock;	/* GGTT entry behind PLANE_SURF_1_A at probe time, 0 if unknown */

bool
XeGfxResident::start(IOService *provider)
{
	if (!IOService::start(provider))
		return false;
	gResident = this;
	registerService();
	return true;
}

/* "xgDrmIoctl" (minor, cmd, user arg, int *errno): DRM for WindowServer, through XeGfxAccel's user client */
IOReturn
XeGfxResident::callPlatformFunction(const OSSymbol *name, bool wait, void *p1, void *p2, void *p3, void *p4)
{
	if (name && name->isEqualTo("xgDrmIoctl") && p4) {
		*(int *)p4 = xg_fd_remote_ioctl((int)(uintptr_t)p1, (unsigned long)p2, (unsigned long long)(uintptr_t)p3);
		return kIOReturnSuccess;
	}
	/* "xgDrmOpen" (const char *node, int *minor, -, int *errno) and "xgDrmClose" (minor, -, -, int *errno): a node
	 * opened through XeGfxAccel's user client for an app whose sandbox forbids opening it */
	if (name && name->isEqualTo("xgDrmOpen") && p1 && p2 && p4) {
		*(int *)p4 = xg_fd_remote_open((const char *)p1, (int *)p2);
		return kIOReturnSuccess;
	}
	if (name && name->isEqualTo("xgDrmClose") && p4) {
		*(int *)p4 = xg_fd_remote_close((int)(uintptr_t)p1);
		return kIOReturnSuccess;
	}
	/* "xgTrace" (const char *line): XeGfxAccel's state, stored with the console trace (thread context only) */
	if (name && name->isEqualTo("xgTrace") && p1 && gLogLock) {
		IOInterruptState is = IOSimpleLockLockDisableInterrupt(gLogLock);
		strlcpy(gAccel, (const char *)p1, sizeof(gAccel));
		gAccelSeq++;
		IOSimpleLockUnlockEnableInterrupt(gLogLock, is);
		return kIOReturnSuccess;
	}
	/* "xgScanoutMap" (const uint64_t *pages, n, pat, struct {uint64_t offset; int err;} *) and "xgScanoutUnmap"
	 * (offset, -, -, int *errno): a GGTT range over a frame's pages for the display plane (thread context) */
	if (name && name->isEqualTo("xgScanoutMap") && p1 && p4) {
		xg_td_in in(XG_TD_MUST);
		struct { unsigned long long off; int err; } *o = (decltype(o))p4;
		o->err = xg_i915_scanout_map((const unsigned long long *)p1, (unsigned)(uintptr_t)p2, (unsigned)(uintptr_t)p3, &o->off);
		return kIOReturnSuccess;
	}
	if (name && name->isEqualTo("xgScanoutUnmap") && p4) {
		xg_td_in in(XG_TD_MUST);
		*(int *)p4 = xg_i915_scanout_unmap((unsigned long long)(uintptr_t)p1);
		return kIOReturnSuccess;
	}
	/* "xgGtMin" (mhz or 0 to read, unsigned *was, unsigned *top, int *errno): the GPU's minimum clock (thread context) */
	if (name && name->isEqualTo("xgGtMin") && p2 && p3 && p4) {
		xg_td_in in(XG_TD_MUST);
		*(int *)p4 = (gRunning || gStage < 4) ? ENXIO :
		    xg_i915_gt_min((unsigned int)(uintptr_t)p1, (unsigned int *)p2, (unsigned int *)p3);
		return kIOReturnSuccess;
	}
	/* "xgBusy" (u64 *now_ns, u64 busy_ns[5], u64 *mem): engine busy time, for XeGfxAccel's utilization */
	if (name && name->isEqualTo("xgBusy") && p1 && p2 && p3) {
		xg_td_in in(XG_TD_MUST);
		return !gRunning && gStage >= 4 && xg_i915_busy((unsigned long long *)p1, (unsigned long long *)p2, (unsigned long long *)p3) == 0 ?
		    kIOReturnSuccess : kIOReturnNotReady;
	}
	/* "xgDesktop" (width, height): the size of the desktop now, for the store of ready pages (thread context) */
	if (name && name->isEqualTo("xgDesktop")) {
		xg_td_in in(XG_TD_MUST);
		xg_vm_pool_desktop((unsigned int)(uintptr_t)p1, (unsigned int)(uintptr_t)p2);
		return kIOReturnSuccess;
	}
	/* "xgVblank" (void (*fn)(void *), void *arg, int on): pipe A's vblank interrupt for XeGfxIntelFB */
	if (name && name->isEqualTo("xgVblank"))
		return xg_vblank_set((void (*)(void *))p1, p2, (int)(uintptr_t)p3) == 0 ? kIOReturnSuccess : kIOReturnNotReady;
	return IOService::callPlatformFunction(name, wait, p1, p2, p3, p4);
}
OSDefineMetaClassAndStructors(XeGfxResident, IOService)

static void
xg_wdog_fire(thread_call_param_t, thread_call_param_t)
{
	/* the panic report is the only record a stall leaves, so it carries the end of the driver's log (N-224) */
	static char tail[3072];
	size_t n = MIN(gLogLen, sizeof(tail) - 1);

	if (!gRunning)
		return;
	memcpy(tail, gLog + gLogLen - n, n);	/* no lock: the stalled thread may hold it; a torn line is fine here */
	tail[n] = 0;
	panic("XeGfx: stage %d stalled for %d s at progress %d\n--- last driver log ---\n%s", gRunning, gWdog,
	    xg_progress, tail);
}

/* ---- stage 2: read-only look at the iGPU and the PCH watchdog, published as XeGfxProbe ---- */

static void
xg_put(OSDictionary *d, const char *k, uint64_t v, int bits = 32)
{
	OSNumber *n = OSNumber::withNumber(v, bits);

	if (n) {
		d->setObject(k, n);
		n->release();
	}
}

static IOPCIDevice *
xg_find_pci(uint16_t vendor, uint8_t cls, uint8_t sub)
{
	IOPCIDevice *found = nullptr;
	OSDictionary *m = IOService::serviceMatching("IOPCIDevice");
	OSIterator *it = m ? IOService::getMatchingServices(m) : nullptr;

	OSSafeReleaseNULL(m);
	if (!it)
		return nullptr;
	while (OSObject *o = it->getNextObject()) {
		IOPCIDevice *p = OSDynamicCast(IOPCIDevice, o);
		if (p && p->configRead16(kIOPCIConfigVendorID) == vendor &&
		    p->configRead8(kIOPCIConfigClassCode + 2) == cls && p->configRead8(kIOPCIConfigClassCode + 1) == sub) {
			found = p;
			found->retain();
			break;
		}
	}
	it->release();
	return found;
}

/* a MUX in discrete mode leaves the iGPU as display-other (0x0380) instead of VGA (0x0300) */
static IOPCIDevice *
xg_find_igpu(void)
{
	IOPCIDevice *gpu = xg_find_pci(0x8086, 0x03, 0x00);

	return gpu ? gpu : xg_find_pci(0x8086, 0x03, 0x80);
}

static int
xg_probe(void)
{
	OSDictionary *d = OSDictionary::withCapacity(32);
	IOPCIDevice *gpu = xg_find_igpu(), *smb = xg_find_pci(0x8086, 0x0c, 0x05);
	int rc = 1;

	if (!d)
		return -12;
	if (!gpu) {
		rc = -19;
		goto out;
	}
	xg_progress = 21;
	xg_put(d, "device-id", gpu->configRead16(kIOPCIConfigDeviceID), 16);
	xg_put(d, "revision", gpu->configRead8(kIOPCIConfigRevisionID), 8);
	xg_put(d, "subsystem", gpu->configRead32(kIOPCIConfigSubSystemVendorID));
	xg_put(d, "command", gpu->configRead16(kIOPCIConfigCommand), 16);
	xg_put(d, "ggc", gpu->configRead16(0x50), 16);
	for (int bar = 0; bar < 2; bar++) {
		IODeviceMemory *m = gpu->getDeviceMemoryWithRegister((UInt8)(kIOPCIConfigBaseAddress0 + bar * 8));
		char k[16];
		snprintf(k, sizeof(k), "bar%d-base", bar * 2);
		xg_put(d, k, m ? m->getPhysicalSegment(0, NULL, kIOMemoryMapperNone) : 0, 64);
		snprintf(k, sizeof(k), "bar%d-size", bar * 2);
		xg_put(d, k, m ? m->getLength() : 0, 64);
	}
	/* register reads only, uncached BAR0 map; never BAR2 or stolen memory (Wa_22018444074) */
	if (gpu->configRead16(kIOPCIConfigCommand) & kIOPCICommandMemorySpace) {
		IOMemoryMap *mm = gpu->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
		if (mm) {
			volatile uint32_t *r = (volatile uint32_t *)mm->getVirtualAddress();
			static const struct { const char *k; uint32_t off; } regs[] = {
				{ "gmd-id-graphics", 0xd8c }, { "gmd-id-display", 0x510a0 },
				{ "dsm-base-lo", 0x1080c0 }, { "dsm-base-hi", 0x1080c4 },
				{ "pcode-stolen-access", 0x138914 },
				{ "transconf-a", 0x70008 }, { "pipe-frmcount-a", 0x70040 },
				{ "plane-ctl-1-a", 0x70180 }, { "plane-stride-1-a", 0x70188 }, { "plane-size-1-a", 0x70190 },
				{ "plane-surf-1-a", 0x7019c },
			};
			xg_progress = 22;
			for (auto &e : regs)
				xg_put(d, e.k, r[e.off / 4]);
			gPipeLit = (r[0x70008 / 4] & 0x80000000u) != 0;
			xg_put(d, "pipe-a-lit", gPipeLit, 8);
			if (mm->getLength() >= 16ull << 20) {
				uint32_t surf = r[0x7019c / 4] & ~0xfffu;
				volatile uint64_t *gtt = (volatile uint64_t *)(mm->getVirtualAddress() + (8ull << 20));
				gSurfPte = gtt[surf >> 12];
				xg_put(d, "ggtt-pte-surf", gSurfPte, 64);
				if (gPipeLit && (gSurfPte & 1)) {
					/* linear stride is in 64-byte units; PLANE_SIZE holds height - 1 in bits 31:16 */
					xg_boot_fb_phys = gSurfPte & 0x3ffffffff000ull;	/* GEN12_GGTT_PTE_ADDR_MASK */
					const uint32_t stride = r[0x70188 / 4] & 0x7ff;
					xg_boot_fb_size = (uint64_t)stride * 64 *
					    fbr_lines((volatile u8 *)r, surf, stride, (r[0x70190 / 4] >> 16) + 1);
					xg_put(d, "boot-fb-size", xg_boot_fb_size, 64);
				}
			}
			mm->release();
		} else {
			rc = -5;
		}
	}
	xg_progress = 23;
	/* PCH TCO watchdog (SMBus function, TCOBASE at config 0x50, TCOCTL 0x54), I/O port reads only */
	if (smb) {
		uint16_t tcobase = smb->configRead16(0x50) & 0xffe0;
		uint32_t tcoctl = smb->configRead32(0x54);
		xg_put(d, "tco-base", tcobase, 16);
		xg_put(d, "tco-ctl", tcoctl);
		if (tcobase && (tcoctl & (1 << 8))) {
			xg_put(d, "tco-rld", inw(tcobase + 0x0), 16);
			xg_put(d, "tco1-sts", inw(tcobase + 0x4), 16);
			xg_put(d, "tco2-sts", inw(tcobase + 0x6), 16);
			xg_put(d, "tco1-cnt", inw(tcobase + 0x8), 16);
			xg_put(d, "tco2-cnt", inw(tcobase + 0xa), 16);
			xg_put(d, "tco-tmr", inw(tcobase + 0x12), 16);
		}
	}
out:
	xg_put(d, "result", (uint32_t)rc);
	if (gResident)
		gResident->setProperty("XeGfxProbe", d);
	d->release();
	OSSafeReleaseNULL(gpu);
	OSSafeReleaseNULL(smb);
	return rc;
}

static uint32_t gBootSurf;	/* PLANE_SURF_1_A after i915 ran: the boot surface's GGTT offset */

/* after i915 has run: the panel must still scan out the boot surface through the same GGTT entry, and pipe A must
 * still count frames; otherwise the desktop is black even though WindowServer looks fine */
static int
xg_display_check(void)
{
	OSDictionary *d = OSDictionary::withCapacity(8);
	IOPCIDevice *gpu = xg_find_igpu();
	IOMemoryMap *mm = gpu ? gpu->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache) : nullptr;
	int rc = -6;

	if (!gPipeLit && d) {
		/* nothing of ours on the panel to lose; say so instead of failing on a stopped frame counter */
		xg_put(d, "skipped-pipe-a-off", 1, 8);
		xg_put(d, "result", 1);
		if (gResident)
			gResident->setProperty("XeGfxPost", d);
		rc = 1;
	} else if (mm && d && mm->getLength() >= 16ull << 20) {
		volatile uint32_t *r = (volatile uint32_t *)mm->getVirtualAddress();
		uint32_t surf = r[0x7019c / 4] & ~0xfffu, f0 = r[0x70040 / 4];
		gBootSurf = surf;
		uint64_t pte = ((volatile uint64_t *)(mm->getVirtualAddress() + (8ull << 20)))[surf >> 12];
		IOSleep(100);
		uint32_t f1 = r[0x70040 / 4];
		xg_put(d, "plane-surf-1-a", surf);
		xg_put(d, "ggtt-pte-surf", pte, 64);
		xg_put(d, "frmcount-delta", f1 - f0);
		rc = (gSurfPte && pte != gSurfPte) ? -71 : (f1 == f0 ? -70 : 1);
		xg_put(d, "result", (uint32_t)rc);
		if (gResident)
			gResident->setProperty("XeGfxPost", d);
	}
	OSSafeReleaseNULL(d);
	OSSafeReleaseNULL(mm);
	OSSafeReleaseNULL(gpu);
	return rc;
}

/* i915 probe succeeds even when GuC loading failed and the GT was wedged; fail stage 4 on that instead */
static int
xg_gt_check(void)
{
	struct xg_i915_state st;
	OSDictionary *d = OSDictionary::withCapacity(10);
	int rc = xg_i915_state(&st) == 0 ? 1 : -19;

	if (rc == 1 && st.wedged)
		rc = -5;
	else if (rc == 1 && (st.guc_status != 10 || !st.guc_submission))
		rc = -62;	/* 10 is INTEL_UC_FIRMWARE_RUNNING */
	/* xegfx.gtawake=1|2: zep245's whole-Mac freezes stopped only with forcewake held on all domains (I-116) */
	int awake = rc != 1 ? 0 : xg_i915_gtawake(xg_env_has("xegfx.gtawake=2") ? 2 : xg_env_has("xegfx.gtawake=1") ? 1 : 0);
	if (d) {
		xg_put(d, "gts", st.gts, 8);
		xg_put(d, "wedged", st.wedged, 8);
		xg_put(d, "guc-fw-status", (uint32_t)st.guc_status);
		xg_put(d, "guc-version", st.guc_ver);
		xg_put(d, "guc-submission", st.guc_submission, 8);
		xg_put(d, "huc-fw-status", (uint32_t)st.huc_status);
		xg_put(d, "gsc-fw-status", (uint32_t)st.gsc_status);
		xg_put(d, "engines", st.engines, 8);
		xg_put(d, "render-minor", (uint32_t)st.render_minor);
		xg_put(d, "gtawake-gts", (uint32_t)awake);
		xg_put(d, "result", (uint32_t)rc);
		if (gResident)
			gResident->setProperty("XeGfxGt", d);
		d->release();
	}
	return rc;
}

/*
 * stage 7: hand the GPU to the Metal accelerator (XeGfxAccel, NMXAccel built over XeGfx). Its personality matches
 * only an IOPCIDevice with nmxgpu-claimed, so nothing matched the live iGPU at boot; registerService re-runs matching
 * on the nub, which adds the accelerator in its own match category and leaves every existing client alone.
 */
static bool xg_power_start(IOPCIDevice *gpu);
static int gPmOn = -1;	/* xegfxpm=0, 1 (default) or 2, or debug.xegfx_pm; -1 until the boot-arg has been read */
static int
xg_accel_claim(void)
{
	IOPCIDevice *gpu = xg_find_igpu();

	if (gpu == nullptr)
		return -19;
	gpu->setProperty("nmxgpu-claimed", kOSBooleanTrue);
	gClaimed = true;	/* before matching runs again: XeGfxBoot then knows the stages are done */
	gpu->registerService();
	if (gPmOn < 0) {
		int on = 1;
		PE_parse_boot_argn("xegfxpm", &on, sizeof(on));
		gPmOn = on == 1 || on == 2 ? on : 0;
		if (PE_parse_boot_argn("xegfxrevive", &on, sizeof(on)) && on >= 0 && on <= 100)
			xg_revive_max = on;
	}
	if (gPmOn > 0 && !xg_power_start(gpu))
		IOLog("XeGfx: sleep: could not join the power tree\n");
	gpu->release();
	return 1;
}

/*
 * The GPU's place in macOS's power tree, below its PCI device: told to go down before the device does and to come up
 * after it, in a full wake and in a dark one alike. On unless xegfxpm=0 (or debug.xegfx_pm=0 while awake); 2 also asks
 * for the PCI function in D3 when the display went down as well (xg_d3.h).
 */
class XeGfxPower : public IOService {
	OSDeclareDefaultStructors(XeGfxPower)
public:
	bool start(IOService *provider) override;
	IOReturn setPowerState(unsigned long state, IOService *device) override;
};
OSDefineMetaClassAndStructors(XeGfxPower, IOService)

static XeGfxPower *gPower;

bool
XeGfxPower::start(IOService *provider)
{
	static IOPMPowerState st[2] = {
	    { kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
	    { kIOPMPowerStateVersion1, kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 } };

	if (!IOService::start(provider))
		return false;
	PMinit();
	provider->joinPMtree(this);
	if (registerPowerDriver(this, st, 2) != IOPMNoErr) {
		PMstop();
		return false;
	}
	changePowerStateTo(1);
	registerService();
	return true;
}

/* on a thread of the power tree, which waits for the answer before it takes the PCI device down */
IOReturn
XeGfxPower::setPowerState(unsigned long state, IOService *)
{
	xg_td_in in(XG_TD_MUST);
	IOPCIDevice *gpu = OSDynamicCast(IOPCIDevice, getProvider());

	if (state == 0) {
		if (gPmOn > 0 && xg_i915_pm_suspend(0) == 0 && gPmOn == 2 && xgD3Down(gpu, XG_D3_GPU, XG_D3_SCREEN))
			IOLog("XeGfx: sleep: the GPU and the display are down, PCI function to D3\n");
	} else {
		xgD3Up(gpu, XG_D3_GPU);
		xg_i915_pm_resume();	/* also when it has been turned off meanwhile */
	}
	return kIOPMAckImplied;
}

static bool
xg_power_start(IOPCIDevice *gpu)
{
	if (gPower)
		return true;
	XeGfxPower *p = OSTypeAlloc(XeGfxPower);
	if (!p)
		return false;
	if (!p->init() || !p->attach(gpu)) {
		p->release();
		return false;
	}
	if (!p->start(gpu)) {
		p->detach(gpu);
		p->release();
		return false;
	}
	gPower = p;
	return true;
}

/* stage 5: a kernel request per engine proves GuC submission, the MSI path and the breadcrumb wake together */
static int
xg_exec_check(void)
{
	static struct xg_i915_exec ex;
	unsigned int irq0 = xg_pci_irqs;
	OSDictionary *d = OSDictionary::withCapacity(XG_I915_MAX_ENGINES + 4);
	int rc = xg_i915_exec(&ex, 2000) == 0 ? 1 : -19;

	if (rc == 1 && (ex.engines == 0 || ex.done != ex.engines))
		rc = -62;
	if (d) {
		for (int i = 0; i < ex.engines; i++) {
			char k[24];
			snprintf(k, sizeof(k), "%s-ns", ex.name[i]);
			xg_put(d, k, (uint64_t)ex.ns[i], 64);
			snprintf(k, sizeof(k), "%s-err", ex.name[i]);
			xg_put(d, k, (uint32_t)ex.err[i]);
		}
		xg_put(d, "engines", ex.engines, 8);
		xg_put(d, "done", ex.done, 8);
		xg_put(d, "irqs", xg_pci_irqs - irq0);
		xg_put(d, "result", (uint32_t)rc);
		if (gResident)
			gResident->setProperty("XeGfxExec", d);
		d->release();
	}
	return rc;
}

/* stage 6: the GPU writes memory the CPU then reads, through the GGTT, on every engine that can */
static int
xg_store_check(void)
{
	static struct xg_i915_store sd;
	OSDictionary *d = OSDictionary::withCapacity(2 * XG_I915_MAX_ENGINES + 3);
	int rc = xg_i915_store(&sd, 2000) == 0 ? 1 : -19;

	if (rc == 1 && (sd.engines == 0 || sd.ok != sd.engines))
		rc = -5;
	if (d) {
		for (int i = 0; i < sd.engines; i++) {
			char k[24];
			snprintf(k, sizeof(k), "%s-got", sd.name[i]);
			xg_put(d, k, sd.got[i]);
			snprintf(k, sizeof(k), "%s-err", sd.name[i]);
			xg_put(d, k, (uint32_t)sd.err[i]);
		}
		xg_put(d, "engines", (uint32_t)sd.engines, 8);
		xg_put(d, "ok", (uint32_t)sd.ok, 8);
		xg_put(d, "result", (uint32_t)rc);
		if (gResident)
			gResident->setProperty("XeGfxStore", d);
		d->release();
	}
	return rc;
}

/* stage 4's framebuffer move: statuses of its own, clear of fbr_run's -1..-6 so debug.xegfx_results can tell them apart */
#define XG_FBMOVE_MEM_OFF	(-80)	/* the iGPU's memory decoding is off */
#define XG_FBMOVE_NO_BAR0	(-81)	/* BAR0 (registers and GGTT) did not map, or is shorter than 16 MiB */

/*
 * Stage 4, before i915 starts (WTLIntelGfx issue #13): the firmware's boot framebuffer must not cross GUC_GGTT_TOP,
 * because i915 maps the GuC image at that top and pins rings just below it. Its GGTT entries are copied to a free
 * range below it and PLANE_SURF follows at vblank (xg_fbreloc.h). No GPU driver has used the GGTT in this boot yet,
 * so a target that holds an earlier boot's entries may be taken (FBR_RECLAIM).
 * Returns 1 when nothing needed doing or the move worked, a negative errno-style value when the framebuffer is in the
 * GuC area and could not be moved; stage 4 then stops before i915 starts.
 */
static int
xg_fbmove_stage4(void)
{
	IOPCIDevice *gpu = xg_find_igpu();
	IOMemoryMap *mm = nullptr;
	struct fbr_result r;
	char buf[320];
	int rc = 1;

	if (!gpu)
		return -ENODEV;
	if (!(gpu->configRead16(kIOPCIConfigCommand) & kIOPCICommandMemorySpace)) {
		gpu->release();
		return XG_FBMOVE_MEM_OFF;
	}
	mm = gpu->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0, kIOMapInhibitCache);
	if (!mm || mm->getLength() < (16ull << 20)) {
		OSSafeReleaseNULL(mm);
		gpu->release();
		return XG_FBMOVE_NO_BAR0;
	}
	fbr_run((volatile u8 *)mm->getVirtualAddress(), FBR_APPLY | FBR_RECLAIM, &r);
	switch (r.status) {
	case FBR_MOVED:
	case FBR_NOT_NEEDED:
		break;
	case FBR_PIPE_OFF:
	case FBR_PLANE_OFF:
	case FBR_PTE_INVALID:
	case FBR_BAD_SIZE:
		/* no framebuffer to move: stage 4 goes on as before, its reserve step is skipped as before */
		break;
	default:
		rc = r.status;	/* NO_TARGET, NO_LATCH: the framebuffer stays in the GuC area, so i915 must not start */
		break;
	}
	snprintf(buf, sizeof(buf), "stage 4 boot framebuffer move: status %d, surf 0x%x -> 0x%x, size 0x%llx, pages %u%s",
	         r.status, r.old_surf, r.new_surf, r.size, r.pages, r.reclaimed ? " (reclaimed)" : "");
	IOLog("XeGfx: %s\n", buf);
	gpu->setProperty("xegfx-fbmove", buf);
	mm->release();
	gpu->release();
	return rc;
}

static int
xg_run_stage(int s)
{
	int rc = 1;

	gRunning = s;
	xg_progress = s * 10;
	gTraceOn = xg_env_has("xegfx.nvram_trace=1");
	xg_spin_panic = !xg_env_has("xegfx.spin_panic=0");
	if (gTraceOn) {
		xg_trace_write();
		thread_call_enter(gTraceCall);
	}
	/* xegfx.irqoff_check=0 turns the checker off: N-290 passed with it, is its 20 ms wakeup the fix? */
	if (gIrqoffCall && !xg_env_has("xegfx.irqoff_check=0") && OSCompareAndSwap(0, 1, &gIrqoffArmed))
		xg_irqoff_check(nullptr, nullptr);
	if (gWdogCall && gWdog > 0) {
		uint64_t dl;
		clock_interval_to_deadline(gWdog, NSEC_PER_SEC, &dl);
		thread_call_enter_delayed(gWdogCall, dl);
	}
	if (s == 2) {
		rc = xg_probe();
	} else if (s == 4 && (rc = xg_fbmove_stage4()) < 0) {
		/* the framebuffer is in the GuC area and was not moved: i915 does not start (see xg_fbmove_stage4) */
	} else {
		xg_start_stage(s);
		if (s == 1 && xg_vm_vmap_selftest() != 0)
			rc = -12;	/* the vmap path i915 needs from its first GGTT setup on (N-221) */
		if (s == 3) {
			/* every IOPCIDevice into newbus (config reads only), then vgapci on the Intel display function so
			 * stage 4's drm drivers have a device to probe; the old PCI personality used to trigger this */
			IOPCIDevice *gpu = xg_find_igpu();
			int any = 0, err = gpu ? 0 : ENODEV;
			/* firmware loads and every buffer would go to the wrong memory: the GPU never starts, so say why instead */
			if (xg_dma_iommu_active() && !PE_parse_boot_argn("-xegfxvtd", &any, sizeof(any))) {
				IOLog("XeGfx: VT-d translates the iGPU's memory addresses, and XeGfx does not support that: not starting. "
				    "Set DisableIoMapper in OpenCore, or turn VT-d off in the BIOS (-xegfxvtd starts anyway)\n");
				err = ENOTSUP;
			}
			if (err == 0)
				err = xg_pci_xnu_start(gpu);
			OSSafeReleaseNULL(gpu);
			rc = err ? -err : 1;
			xg_newbus_dump();
		}
		if (s == 4) {
			rc = xg_display_check();
			if (rc == 1 && !xg_drm_attached())
				rc = -19;	/* the init routines ran but no drm driver bound the GPU */
			if (rc == 1) {
				xg_i915_map_init();
				rc = xg_gt_check();
			}
			if (rc == 1 && gPipeLit && gBootSurf && xg_boot_fb_size) {
				int err = xg_i915_reserve_bootfb(gBootSurf, xg_boot_fb_size);

				IOLog("XeGfx: boot surface GGTT 0x%x + %llu reserved: %d%s\n", gBootSurf, xg_boot_fb_size, err,
				    (err == -28 && gBootSurf >= 0xfee00000u) ? " (expected: i915 keeps the range above the GuC top)" : "");
				/* -ENOSPC at or above GUC_GGTT_TOP is i915's own GuC-top reservation, which keeps it free (N-256) */
				if (err == -28 && gBootSurf < 0xfee00000u)
					rc = -28;	/* something else sits there: compositing into it would overwrite it */
			}
		}
	}
	if (s == 5)
		rc = xg_exec_check();
	if (s == 6)
		rc = xg_store_check();
	if (s == 7)
		rc = xg_accel_claim();
	if (gWdogCall)
		thread_call_cancel(gWdogCall);
	if (gTraceOn) {
		gTraceOn = false;
		thread_call_cancel(gTraceCall);
		xg_trace_write();	/* the stage's end state, s0 */
	}
	gRunning = 0;
	return rc;
}

static int
xg_run_to(int v)
{
	xg_td_in in(XG_TD_MUST);
	IOLockLock(gStageLock);
	while (gStage < v) {
		int s = gStage + 1, rc = xg_run_stage(s);
		gResult[s] = rc;
		if (gResident)
			gResident->setProperty("XeGfxStage", (unsigned long long)s, 32);
		if (rc < 0)
			break;
		gStage = s;
	}
	int done = gStage;
	IOLockUnlock(gStageLock);
	return done;
}

static int
xegfx_stage_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int v = gStage, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v < 0 || v > 7)
		return EINVAL;
	xg_run_to(v);
	return 0;
}

/*
 * Native boot (boot-arg xegfxboot=1): IOKit matches this class on the iGPU like any GPU driver, and a kernel thread
 * does what the test script did from userspace: stages 1-7, then arms the accelerator's display pipe. The service
 * stays busy while the stages run. NVRAM xegfx-boot-starts guards it: a start is counted before the hardware is touched
 * and cleared by userspace once the desktop is confirmed; a count left over makes the next boot decline, so XeGfx
 * stays unloaded and the manual path still works. -xegfxoff declines always.
 * Two cases leave no count behind: an iGPU that is display-other (0x0380: the BIOS or a MUX gave the panel to the
 * discrete GPU) is declined before counting, and stages that fail with an error are uncounted once the Mac has stayed
 * up for three more minutes. So is a start whose framebuffer declined (its own guard, xeintelfb-starts): nothing here
 * failed, and the count would keep XeGfx off when the framebuffer gets its retry. All used to make the next boot on the Intel panel come up without Metal.
 * After a declined boot that stays up three minutes the next one tries again, once (xg_guard.h). Stages run by hand make
 * IOKit match this class again (stage 7): that late start only arms the display and is not counted. WindowServer has asked
 * for the display by then and composites on the CPU, so nothing would ever confirm it, and the next boot declined.
 */
#define XG_BOOT_VAR "xegfx-boot-starts"

static unsigned
xg_boot_starts(IORegistryEntry *o)
{
	OSObject *v = o->copyProperty(XG_BOOT_VAR);
	OSData *d = OSDynamicCast(OSData, v);
	unsigned n = (d && d->getLength() >= 1) ? *(const unsigned char *)d->getBytesNoCopy() : 0;

	OSSafeReleaseNULL(v);
	return n;
}

static void
xg_boot_write(unsigned n)
{
	IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane);

	if (o == nullptr)
		return;
	/* a zero, as XeGfxIntelFB writes it: removing the variable did not always reach NVRAM; both read as "no start" */
	unsigned char v = (unsigned char)n;
	if (OSData *d = OSData::withBytes(&v, 1)) {
		o->setProperty(XG_BOOT_VAR, d);
		d->release();
	}
	if (IODTNVRAM *nv = OSDynamicCast(IODTNVRAM, o))
		nv->sync();
	o->release();
}

static bool gBootCounted;	/* this boot's start is in the count */

static void
xg_boot_uncount(void)
{
	if (gBootCounted)
		xg_boot_write(0);
}

/* three minutes after a declined start: the next boot gets the one retry, if it was not used yet */
static void
xg_boot_quiet(thread_call_param_t, thread_call_param_t)
{
	IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane);

	if (o == nullptr)
		return;
	unsigned n = xg_boot_starts(o), r = xg_guard_after_quiet_boot(n);
	o->release();
	if (r != n) {
		xg_boot_write(r);
		IOLog("XeGfx: boot: the next boot tries the native start once more\n");
	} else if (xg_guard_off(n)) {
		IOLog("XeGfx: boot: the retry was not confirmed either: off until " XG_BOOT_VAR " is cleared\n");
	}
}

static unsigned
xg_uptime_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return (unsigned)(ns / NSEC_PER_MSEC);
}

/* the accelerator and AGDC publish their sysctls when their own start finishes, so retry until the write is accepted */
static bool
xg_boot_set(const char *name, int v)
{
	for (int i = 0; i < 150; i++) {
		if (sysctlbyname(name, nullptr, nullptr, &v, sizeof(v)) == 0)
			return true;
		IOSleep(100);
	}
	IOLog("XeGfx: boot: sysctl %s=%d never accepted\n", name, v);
	return false;
}

/*
 * IOGraphics gives a framebuffer its controller in IOFramebuffer::open(). Arming the accelerator's display pipe before
 * that delivers a mode change into a NULL controller (panic at CR2 0x120 in getAttributeExt, 2026-12-10). open() also
 * publishes IOFBUIScale while it holds the controller gate, so once the property exists a later call waits for it.
 *
 * The wait is long on purpose. It used to be 60 s. On a 46a6 it ran out, the pipe was then never armed, and every
 * WindowServer after that waited 10 s for it and aborted in CoreDisplay (issue 6; that WindowServer came just after
 * the 60 s is read from the crash times, not seen). The thread only sleeps, and IOKit is not held busy by it.
 */
#define XG_FB_OPEN_WAIT_S 1800
static bool
xg_boot_wait_fb_open(void)
{
	OSDictionary *m = IOService::serviceMatching("XeGfxIntelFramebuffer");
	IOService *fb = m ? IOService::waitForMatchingService(m, 60ULL * NSEC_PER_SEC) : nullptr;
	bool open = false;

	OSSafeReleaseNULL(m);
	unsigned hdmi=0, hdmiBoot=0;
	const bool fastHdmi = PE_parse_boot_argn("xeintelfbhdmi",&hdmi,sizeof hdmi) &&
	    PE_parse_boot_argn("xeintelfbhdmiboot",&hdmiBoot,sizeof hdmiBoot) &&
	    XgHdmiBootPoll::enabled(hdmi,hdmiBoot);
	int slowStart=0;
	if (fb && fastHdmi) {
		unsigned dual=0,nvaccel=0;
		PE_parse_boot_argn("xegfxdual",&dual,sizeof dual);
		PE_parse_boot_argn("nvaccel",&nvaccel,sizeof nvaccel);
		const unsigned fastWindow=XgHdmiBootPoll::window(dual,nvaccel);
		// The first WindowServer's AGDC request can arrive within 20 ms
		// of open; the old 100 ms poll can miss this window. Keep the
		// same IOFBUIScale receipt and the same gated arm; only shorten
		// the sleep for the first 15 seconds, with a normal fallback.
		// NullMoth can hold the IOKit registry busy until its headless
		// accelerator finishes; an explicit dual-GPU boot gets 90 s.
		// The open receipt and all later display gates stay identical.
		const unsigned start=xg_uptime_ms();
		unsigned polls=0;
		while (!open && XgHdmiBootPoll::fast(start,xg_uptime_ms(),fastWindow)) {
			OSObject *p=fb->copyProperty("IOFBUIScale");
			open=p!=nullptr;
			OSSafeReleaseNULL(p);
			++polls;
			if (!open) IOSleep(XgHdmiBootPoll::FastSleepMs);
		}
		IOLog("XeGfx: HDMI fast open receipt=%d elapsed=%u ms polls=%u window=%u dual=%u nvaccel=%u\n",open,xg_uptime_ms()-start,polls,fastWindow,dual,nvaccel);
		if (!open) slowStart=XgHdmiBootPoll::slowPollsUsed(fastWindow);
	}
	for (int i = slowStart; fb && !open && i < XG_FB_OPEN_WAIT_S * 10; i++) {
		if (i == 600)
			IOLog("XeGfx: boot: nobody has opened the framebuffer in 60 s: still waiting\n");
		OSObject *p = fb->copyProperty("IOFBUIScale");
		open = p != nullptr;
		OSSafeReleaseNULL(p);
		if (!open)
			IOSleep(100);
	}
	OSSafeReleaseNULL(fb);
	if (!open)
		IOLog("XeGfx: boot: the framebuffer was never opened: the display pipe stays off\n");
	return open;
}

/*
 * AGDC and the display pipe capability have to be there before anyone opens the framebuffer. WindowServer asks
 * IOPresentment for its display map once, about 20 ms after the open; without AGDC it gets none, composites in
 * software and the first WindowServer of every boot crashes (3 of 3 boots, 2026-12-10). Neither write calls into the
 * framebuffer. AGDC comes up on a thread call and wants the framebuffer service to exist, so wait for it, and ask
 * again only when it reports a failure.
 */
static bool
xg_boot_publish_display_services(void)
{
	if (!xg_boot_set("debug.xegfx_agdc_k5", 1) || !xg_boot_set("debug.xeaccel_iop", 1) ||
	    !xg_boot_set("debug.xegfx_agdc", 1))
		return false;
	for (int i = 0; i < 1500; i++) {
		int up = 0, v = 1;
		size_t len = sizeof(up);

		if (sysctlbyname("debug.xegfx_agdc", &up, &len, nullptr, 0) == 0) {
			if (up == 1)
				return true;
			if (up < 0 && i % 10 == 9)
				sysctlbyname("debug.xegfx_agdc", nullptr, nullptr, &v, sizeof(v));
		}
		IOSleep(10);
	}
	IOLog("XeGfx: boot: AGDC never came up\n");
	return false;
}

/*
 * The accelerator registers the panel only after the framebuffer has published to it, which can come after the
 * framebuffer is open. A write before that is accepted and does nothing, and WindowServer then gets no Metal device
 * and aborts in CoreDisplay (2026-12-10), so write until debug.xeaccelfb reads 1.
 */
static bool
xg_boot_arm_display(void)
{
	for (int i = 0; i < 300; i++) {
		int v = 3, armed = 0;
		size_t len = sizeof(armed);

		sysctlbyname("debug.xeaccelfb", nullptr, nullptr, &v, sizeof(v));
		if (sysctlbyname("debug.xeaccelfb", &armed, &len, nullptr, 0) == 0 && armed == 1)
			return true;
		IOSleep(50);
	}
	IOLog("XeGfx: boot: the accelerator never took the display\n");
	return false;
}

class XeGfxBoot : public IOService {
	OSDeclareDefaultStructors(XeGfxBoot)
public:
	IOService *probe(IOService *provider, SInt32 *score) override;
	bool start(IOService *provider) override;
private:
	static void run(void *self, wait_result_t);
};
OSDefineMetaClassAndStructors(XeGfxBoot, IOService)

IOService *
XeGfxBoot::probe(IOService *provider, SInt32 *score)
{
	int on = 0, off = 0;

	if (PE_parse_boot_argn("-xegfxoff", &off, sizeof(off)))
		return nullptr;
	if (!PE_parse_boot_argn("xegfxboot", &on, sizeof(on)) || on != 1)
		return nullptr;
	IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
	if (pci && pci->configRead8(kIOPCIConfigClassCode + 2) == 0x03 && pci->configRead8(kIOPCIConfigClassCode + 1) == 0x80) {
		IOLog("XeGfx: boot: the iGPU is not the VGA device (class 0380), the panel is on another GPU: declining\n");
		return nullptr;
	}
	IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane);
	if (o == nullptr)
		return nullptr;
	unsigned n = xg_boot_starts(o);
	o->release();
	/* declined for the whole boot, also after xg_boot_quiet() has allowed the next one */
	static bool declined = false;
	if (!gClaimed && (declined || xg_guard_off(n))) {
		if (!declined) {
			declined = true;
			IOLog("XeGfx: boot: the last native start was never confirmed (count 0x%x): declining\n", n);
			if (thread_call_t tc = thread_call_allocate(xg_boot_quiet, nullptr)) {
				uint64_t dl;
				clock_interval_to_deadline(180, NSEC_PER_SEC, &dl);
				thread_call_enter_delayed(tc, dl);
			}
		}
		return nullptr;
	}
	return IOService::probe(provider, score);
}

bool
XeGfxBoot::start(IOService *provider)
{
	if (!IOService::start(provider))
		return false;
	IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane);
	if (o == nullptr)
		return false;
	if (gClaimed) {
		IOLog("XeGfx: boot: the stages were run by hand: this start is not counted\n");
	} else {
		unsigned char n = (unsigned char)xg_guard_after_start(xg_boot_starts(o));
		OSData *d = OSData::withBytes(&n, 1);
		gBootCounted = d && o->setProperty(XG_BOOT_VAR, d);
		OSSafeReleaseNULL(d);
	}
	o->release();
	if (!gClaimed && !gBootCounted)
		return false;	/* no guard, no native boot */
	thread_t t;
	adjustBusy(1);
	retain();
	if (kernel_thread_start(&XeGfxBoot::run, this, &t) != KERN_SUCCESS) {
		release();
		adjustBusy(-1);
		return false;
	}
	thread_deallocate(t);
	registerService();
	return true;
}

void
XeGfxBoot::run(void *self, wait_result_t)
{
	XeGfxBoot *me = (XeGfxBoot *)self;
	unsigned t0 = xg_uptime_ms();
	int done = xg_run_to(7);
	unsigned t1 = xg_uptime_ms();
	bool services = done == 7 && xg_boot_publish_display_services();
	unsigned t2 = xg_uptime_ms();
	unsigned t3 = 0;
	bool armed = false;

	/* IOKit must be able to go quiet while we wait for whoever opens the framebuffer */
	me->adjustBusy(-1);
	if (services && xg_boot_wait_fb_open()) {
		t3 = xg_uptime_ms();
		armed = xg_boot_arm_display();
	}
	char b[160];
	snprintf(b, sizeof(b), "start %u ms, stages %d at %u ms, display services %d at %u ms, fb open at %u ms, armed %d at %u ms",
	    t0, done, t1, services, t2, t3, armed, xg_uptime_ms());
	me->setProperty("XeGfxBootTimes", b);
	IOLog("XeGfx: boot: %s\n", b);
	bool nofb = false;
	if (done == 7 && !services) {
		OSDictionary *m = IOService::serviceMatching("XeGfxIntelFramebuffer");
		OSIterator *it = m ? IOService::getMatchingServices(m) : nullptr;

		nofb = it != nullptr && it->getNextObject() == nullptr;
		OSSafeReleaseNULL(it);
		OSSafeReleaseNULL(m);
	}
	if (done < 7 || nofb) {
		/* an error, not a hang: if the Mac is still up in three minutes, the next boot may try again */
		IOSleep(180 * 1000);
		xg_boot_uncount();
		if (nofb)
			IOLog("XeGfx: boot: no XeGfxIntelFramebuffer in this boot: start uncounted\n");
		else
			IOLog("XeGfx: boot: stage %d failed cleanly: start uncounted\n", done + 1);
	}
	me->release();
	thread_terminate(current_thread());
}

/* compute stress after stage 6, in chunks: write the seconds, read back 1 (passed) or the negative errno */
static int gStressRc;
static unsigned long long gStressBatches;

static int
xegfx_stress_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int v = gStressRc, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v < 1 || v > 120)
		return EINVAL;
	xg_td_in in(XG_TD_MUST);
	IOLockLock(gStageLock);
	if (gStage < 6) {
		IOLockUnlock(gStageLock);
		return ENXIO;
	}
	struct xg_i915_stress st;
	int rc = xg_i915_stress(&st, v);

	gStressRc = rc ? rc : 1;
	gStressBatches += st.batches;
	IOLog("XeGfx: stress %d: %lld ms, %llu batches (%llu total), %llu walkers, resets %u/%u, slot %d fence %d bad %u postsync %u\n",
	    gStressRc, st.ms, st.batches, gStressBatches, st.walkers, st.resets, st.engine_resets, st.failed_slot,
	    st.fence_error, st.bad_qwords, st.postsync);
	printf("xegfx: stress %d: %lld ms, %llu batches (%llu total), resets %u/%u, slot %d fence %d bad %u postsync %u\n",
	    gStressRc, st.ms, st.batches, gStressBatches, st.resets, st.engine_resets, st.failed_slot,
	    st.fence_error, st.bad_qwords, st.postsync);
	IOLockUnlock(gStageLock);
	return 0;
}

static int
xegfx_results_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	return SYSCTL_OUT(req, gResult, sizeof(gResult));
}

static void
xg_trace_write(void)
{
	static bool kept;
	char b[sizeof(gLast) + 40], line[sizeof(gLast)], accel[sizeof(gAccel)];
	IORegistryEntry *o;
	IOInterruptState is;
	bool accelNew;

	is = IOSimpleLockLockDisableInterrupt(gLogLock);
	memcpy(line, gLast, sizeof(line));
	memcpy(accel, gAccel, sizeof(accel));
	accelNew = gAccelSeq != gAccelTraceSeq;
	gAccelTraceSeq = gAccelSeq;
	gTraceSeq = gLastSeq;
	gTraceProgress = xg_progress;
	IOSimpleLockUnlockEnableInterrupt(gLogLock, is);
	for (char *p = line; *p; p++)
		if (*p == '\n' || *p == '\r')
			*p = '|';
	snprintf(b, sizeof(b), "s%d p%d %s", gRunning, xg_progress, line);
	if ((o = IORegistryEntry::fromPath("/options", gIODTPlane)) == nullptr)
		return;
	if (!kept) {
		/* the last boot's trace survives one more boot, for whoever reads it after a recovery */
		kept = true;
		if (OSObject *old = o->copyProperty("xegfx-step")) {
			o->setProperty("xegfx-step-prev", old);
			old->release();
		}
	}
	if (OSData *d = OSData::withBytes(b, (unsigned)strlen(b))) {
		o->setProperty("xegfx-step", d);
		d->release();
	}
	if (accelNew && accel[0]) {
		snprintf(b, sizeof(b), "spin %llu us/%u %s", xg_spin_max_us, xg_spin_long, accel);
		if (OSData *d = OSData::withBytes(b, (unsigned)strlen(b))) {
			o->setProperty("xegfx-accel", d);
			d->release();
		}
	}
	if (IODTNVRAM *nv = OSDynamicCast(IODTNVRAM, o))
		nv->sync();
	o->release();
}

static void
xg_trace_fire(thread_call_param_t, thread_call_param_t)
{
	uint64_t dl;

	if (!gTraceOn)
		return;
	if (gLastSeq != gTraceSeq || xg_progress != gTraceProgress || gAccelSeq != gAccelTraceSeq)
		xg_trace_write();
	clock_interval_to_deadline(250, NSEC_PER_MSEC, &dl);
	thread_call_enter_delayed(gTraceCall, dl);
}

static void
xg_hold_fire(thread_call_param_t, thread_call_param_t)
{
	panic("XeGfx: a userspace check did not finish in %d s", gHold);
}

/* write N > 0 to panic unless 0 is written within N seconds; the guard brackets its post command with it */
static int
xegfx_hold_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int v = gHold, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v < 0)
		return EINVAL;
	thread_call_cancel(gHoldCall);
	gHold = v;
	if (v > 0) {
		uint64_t dl;
		clock_interval_to_deadline((uint32_t)v, NSEC_PER_SEC, &dl);
		thread_call_enter_delayed(gHoldCall, dl);
	}
	return 0;
}

/* 1 = keep the NVRAM trace running outside the stages too (the guard's WindowServer step: N-251/N-255 froze there) */
static int
xegfx_trace_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int v = gTraceOn ? 1 : 0, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v && !gTraceOn && gTraceCall) {
		gTraceOn = true;
		xg_trace_write();
		thread_call_enter(gTraceCall);
	} else if (!v && gTraceOn) {
		gTraceOn = false;
		thread_call_cancel(gTraceCall);
	}
	return 0;
}
static int
xegfx_spin_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[120];

	snprintf(b, sizeof(b), "max_us %llu long %u panic %d irqs %u handled %u", xg_spin_max_us, xg_spin_long, xg_spin_panic,
	    xg_pci_irqs, xg_pci_handled);
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_spin, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_spin_sysctl, "A",
    "the longest lock spin seen, spins over 10 ms, whether a spin past its limit panics");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_trace, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_trace_sysctl,
    "I", "1 = write the newest console line to NVRAM xegfx-step whenever it changes, outside the stages too");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_stage, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_stage_sysctl,
    "I", "highest XeGfx stage done; write N to run stages up to N (1 shim, 2 probe, 3 bus, 4 drm/i915, 5 exec, 6 store, 7 Metal accelerator)");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_stress, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_stress_sysctl,
    "I", "write seconds (1-120) to run the compute stress; reads 1 passed or the negative errno of the last run");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_results, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_results_sysctl, "S", "per-stage result: 0 not run, 1 pass, negative failure");
static int
xegfx_fd_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[192];

	xg_fd_diag(b, sizeof(b));
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
extern "C" void xg_mem_diag(char *buf, unsigned long len);
static int
xegfx_mem_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[192];

	xg_mem_diag(b, sizeof(b));
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
/* debug.xegfx_freq reads like Linux's gt_*_freq_mhz files; xegfx_freq_min/max/boost write them (MHz) */
static int
xegfx_freq_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[192];

	if (gRunning || gStage < 4)
		snprintf(b, sizeof(b), "i915 not attached");
	else {
		xg_td_in in(XG_TD_MUST);
		xg_i915_freq(b, sizeof(b));
	}
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
static int
xegfx_freq_set_sysctl(struct sysctl_oid *, void *arg1, int, struct sysctl_req *req)
{
	int v = 0, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v <= 0 || gRunning || gStage < 4)
		return EINVAL;
	xg_td_in in(XG_TD_MUST);
	return xg_i915_set_freq((int)(uintptr_t)arg1, (unsigned int)v) ? EINVAL : 0;
}
static int
xegfx_busy_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[224];
	unsigned long long now = 0, t[5] = {}, mem = 0;

	xg_td_in in(XG_TD_MUST);
	if (gRunning || gStage < 4 || xg_i915_busy(&now, t, &mem) != 0)
		snprintf(b, sizeof(b), "i915 not attached");
	else
		snprintf(b, sizeof(b), "now %llu render %llu copy %llu video %llu enhance %llu compute %llu mem %llu", now, t[0], t[1], t[2],
		    t[3], t[4], mem);
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_busy, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_busy_sysctl, "A",
    "ns each kind of GPU engine was busy since boot, and bytes of unpinned GPU memory");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_freq, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_freq_sysctl, "A",
    "GPU frequencies in MHz, as Linux's gt_*_freq_mhz files");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_freq_min, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, (void *)0, 0, xegfx_freq_set_sysctl, "I",
    "write MHz: min_freq_mhz");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_freq_max, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, (void *)1, 0, xegfx_freq_set_sysctl, "I",
    "write MHz: max_freq_mhz");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_freq_boost, CTLTYPE_INT | CTLFLAG_WR | CTLFLAG_LOCKED, (void *)2, 0, xegfx_freq_set_sysctl, "I",
    "write MHz: boost_freq_mhz");
static int
xegfx_pm_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	int v = gPmOn > 0 ? gPmOn : 0, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v < 0 || v > 2 || gRunning || gStage < 7)
		return EINVAL;
	if (v) {
		IOPCIDevice *gpu = xg_find_igpu();
		bool ok = gpu && xg_power_start(gpu);

		OSSafeReleaseNULL(gpu);
		if (!ok)
			return EIO;
	}
	gPmOn = v;
	return 0;
}
/* the whole way down and up while awake: 1 as in a sleep that keeps the GPU's state, 2 with the GPU reset in between, as
 * in one that cuts its power. The desktop stands still for the time it takes. 3 gives the GPU up, as i915 does after a reset
 * that failed: WindowServer and the apps lose it, and it should be back by itself (debug.xegfx_revive). */
static int
xegfx_pm_test_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	static int last;
	int v = last, err = sysctl_handle_int(nullptr, &v, 0, req);

	if (err || !req->newptr)
		return err;
	if (v < 1 || v > 3 || gRunning || gStage < 7)
		return EINVAL;
	xg_td_in in(XG_TD_MUST);
	if (xg_i915_pm_down())
		return EBUSY;
	if (v == 3)
		return xg_i915_wedge() ? EIO : 0;
	int rc = xg_i915_pm_suspend(v == 2);
	if (rc == 0) {
		IOSleep(100);
		rc = xg_i915_pm_resume();
	}
	last = rc ? rc : v;
	return rc ? EIO : 0;
}
static int
xegfx_pm_info_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[384];

	xg_i915_pm_info(b, sizeof(b));
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_pm, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_pm_sysctl, "I",
    "1: the GPU is taken down before a sleep and brought up after it; 2: its PCI function also goes to D3; 0: neither (default 1; boot-arg xegfxpm)");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_pm_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_pm_test_sysctl, "I",
    "test while awake: the GPU down and up, 1 with its state kept, 2 with a reset in between; 3: give it up, ends the session");
SYSCTL_INT(_debug, OID_AUTO, xegfx_revive, CTLFLAG_RW | CTLFLAG_LOCKED, &xg_revive_max, 0,
    "times in ten minutes a GPU that i915 gave up on is started again (0 = never)");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_pm_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0, xegfx_pm_info_sysctl, "A",
    "how the last way down and up went");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_mem, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_mem_sysctl, "A",
    "XeGfx M_NOWAIT reserve per size class and its misses");
/* <wtl> execbuf phase timers (xkpi/src/i915/i915_gem_execbuffer.c) */
extern "C" unsigned long long xg_eb_ns[24], xg_eb_max[24], xg_eb_slow[24], xg_eb_calls, xg_eb_bufs, xg_eb_binds;
static int
xegfx_eb_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	static const char *const name[24] = {"setup", "engine", "lookup", "reloc", "create", "submit", "release",
	    "r_throttle", "r_lock", "r_pin", "r_fences", "r_reserve", "v_pages", "v_rpm", "v_lockvm", "v_work",
	    "v_stash", "v_mapstash", "v_mutex", "v_insert", "v_bind", "v_commit", "v_unlock", "v_end"};
	char b[2048];
	int n = snprintf(b, sizeof(b), "calls %llu bufs %llu binds %llu", xg_eb_calls, xg_eb_bufs, xg_eb_binds);

	for (int i = 0; i < 24 && n < (int)sizeof(b); i++)
		n += snprintf(b + n, sizeof(b) - n, " | %s us %llu max %llu slow %llu", name[i], xg_eb_ns[i] / 1000,
		    xg_eb_max[i] / 1000, xg_eb_slow[i]);
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_eb, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_eb_sysctl, "A",
    "execbuf wall time per phase");
/* </wtl> */
/* <wtl> page cost per kind of object (shim/include/xg_pgstat.h) and the object page chunk switch */
static int
xegfx_pages_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	static const char *const name[XG_PG_N] = {"vp_shmem", "vp_userptr", "vp_other", "up_hold", "up_sg",
	    "hold_iokit", "hold_runs", "obj_alloc", "run_free", "pool_take", "pool_zero", "pool_new",
	    "chunk_direct", "page_single", "hold_segs", "hold_block", "sg_table", "sg_pages", "sg_shrink", "sg_trim",
	    "sg_map", "sg_free", "obj_free", "pool_dirty"};
	const int size = 4096;
	char *b = (char *)IOMalloc(size);
	int mb, err;
	unsigned long clean, dirty;

	xg_vm_pool_info(&mb, &clean, &dirty);
	int n = snprintf(b, size, "chunk %d pool_mb %d clean_pages %lu dirty_pages %lu stretch %d kpages %d kept_maps %u made %lu back %lu over %lu other %lu loose %d made %lu parts %lu", xg_vm_chunk, mb,
	    clean, dirty, xg_vm_stretch, xg_vm_kpages, xg_vm_kept_n, xg_vm_kept_made, xg_vm_kept_back, xg_vm_kept_over,
	    xg_vm_kept_other, xg_vm_loose, xg_vm_loose_made, xg_vm_loose_parts);

	for (int i = 0; i < XG_PG_N && n < size; i++)
		n += snprintf(b + n, size - n, " | %s calls %llu us %llu pages %llu slow %llu max %llu of %llu", name[i],
		    xg_pgstat[i].calls, xg_pgstat[i].ns / 1000, xg_pgstat[i].pages, xg_pgstat[i].slow,
		    xg_pgstat[i].max / 1000, xg_pgstat[i].maxpages);
	err = SYSCTL_OUT(req, b, strlen(b) + 1);
	IOFree(b, size);
	return err;
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_pages, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_pages_sysctl,
    "A", "page cost per kind of GEM object: calls, us, pages, calls over 4 ms, longest us and the pages of that call");
static int
xegfx_copies_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[192];

	snprintf(b, sizeof(b), "alone %d now %u kb %llu made %llu back %llu", xg_vm_alone, xg_vm_left_n, xg_vm_left_bytes >> 10,
	    xg_vm_left_made, xg_vm_left_back);
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_copies, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_copies_sysctl,
    "A", "GPU memory another process still used when its owner ended: kept now, in all, given back (alone -1: not counted)");
static int
xegfx_threads_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	char b[192];

	xg_td_diag(b, sizeof(b));
	return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_threads, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_threads_sysctl, "A", "XeGfx thread shadows in use, and calls refused because there were too many");
static int
xegfx_vm_chunk_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	int v = xg_vm_chunk, err = sysctl_handle_int(oidp, &v, 0, req);

	if (err != 0 || !req->newptr)
		return err;
	if (v < 0 || v > 512 || (v > 1 && (v & (v - 1)) != 0))
		return EINVAL;
	__atomic_store_n(&xg_vm_chunk, v, __ATOMIC_RELAXED);
	return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_vm_chunk, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_vm_chunk_sysctl, "I", "pages per GEM object page allocation (power of two up to 512; 0 = one per page)");
static int
xegfx_vm_pool_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	int mb, err;
	unsigned long clean, dirty;

	xg_vm_pool_info(&mb, &clean, &dirty);
	if ((err = sysctl_handle_int(oidp, &mb, 0, req)) != 0 || !req->newptr)
		return err;
	xg_td_in in(XG_TD_MUST);
	return xg_vm_pool_hand(mb);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_vm_pool, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_vm_pool_sysctl, "I", "MB of zeroed GEM page chunks kept ready off the frame path (needs xegfx_vm_chunk; 0 = off, -1 = by the desktop's size)");
static int
xegfx_vm_loose_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	int on = xg_vm_loose, err;

	if ((err = sysctl_handle_int(oidp, &on, 0, req)) != 0 || req->newptr == USER_ADDR_NULL)
		return err;
	xg_td_in in(XG_TD_MUST);
	return xg_vm_loose_set(on);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_vm_loose, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_vm_loose_sysctl, "I", "1 = the pages of a chunk come from anywhere in memory, with no contiguous search (off by default)");
static int
xegfx_vm_trace_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	int on = xg_vm_trace, err;

	if ((err = sysctl_handle_int(oidp, &on, 0, req)) != 0 || req->newptr == USER_ADDR_NULL)
		return err;
	xg_td_in in(XG_TD_MUST);
	return xg_vm_trace_set(on);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_vm_trace, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_vm_trace_sysctl, "I",
    "a test for issue 32: 1 = memory given back is held for 10 s and a late write to it goes to the log; 2 = make one on purpose");
SYSCTL_ULONG(_debug, OID_AUTO, xegfx_vm_trace_bad, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_vm_trace_bad, "blocks of memory written to after they were given back");
SYSCTL_ULONG(_debug, OID_AUTO, xegfx_vm_trace_seen, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_vm_trace_seen, "blocks of memory held and looked at");
SYSCTL_INT(_debug, OID_AUTO, xegfx_vm_guard, CTLFLAG_RW | CTLFLAG_LOCKED, &xg_vm_guard, 0,
    "1 = no contiguous memory search inside a frame when the pool is empty, and an earlier refill");
SYSCTL_INT(_debug, OID_AUTO, xegfx_hold_block, CTLFLAG_RW | CTLFLAG_LOCKED, &xg_vm_hold_block, 0,
    "1 = user memory held for the GPU as contiguous blocks, not page by page");
SYSCTL_INT(_debug, OID_AUTO, xegfx_vm_stretch, CTLFLAG_RW | CTLFLAG_LOCKED, &xg_vm_stretch, 0,
    "1 = the pages of a GEM object taken and given back a run at a time, not one by one (default)");
static int
xegfx_vm_kpages_sysctl(struct sysctl_oid *oidp, void *, int, struct sysctl_req *req)
{
	int n = xg_vm_kpages, err;

	if ((err = sysctl_handle_int(oidp, &n, 0, req)) != 0 || req->newptr == USER_ADDR_NULL)
		return err;
	xg_td_in in(XG_TD_MUST);
	return xg_vm_kpages_set(n);
}
SYSCTL_PROC(_debug, OID_AUTO, xegfx_vm_kpages, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0,
    xegfx_vm_kpages_sysctl, "I", "freed single pages of kernel memory kept for the next list of a picture's pages (0 = none; 256 by default, up to 512)");
SYSCTL_INT(_debug, OID_AUTO, xegfx_aging, CTLFLAG_RW | CTLFLAG_LOCKED, &xg_aging_fair, 0,
    "1 = a waiting GPU context goes up a priority band by the time without service (default); 0 = by the age of its request");
SYSCTL_QUAD(_debug, OID_AUTO, xegfx_aging_raised, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_aging_raised,
    "GPU requests that went up a priority band");
SYSCTL_QUAD(_debug, OID_AUTO, xegfx_aging_spared, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_aging_spared,
    "looks at an old request whose context was being served, and stayed in its band");
/* </wtl> */
SYSCTL_PROC(_debug, OID_AUTO, xegfx_fd, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_fd_sysctl, "A",
    "XeGfx node instances by state and the fd lock holder");
SYSCTL_INT(_debug, OID_AUTO, xegfx_running, CTLFLAG_RD | CTLFLAG_LOCKED, &gRunning, 0, "stage in progress");
SYSCTL_INT(_debug, OID_AUTO, xegfx_progress, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_progress, 0, "last breadcrumb");
SYSCTL_INT(_debug, OID_AUTO, xegfx_wdog, CTLFLAG_RW | CTLFLAG_LOCKED, &gWdog, 0, "stage stall panic, seconds");
SYSCTL_INT(_debug, OID_AUTO, xegfx_userptr_ro, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_userptr_ro_count, 0,
    "userptr objects held read-only (I-123)");
SYSCTL_INT(_debug, OID_AUTO, xegfx_userptr_gone, CTLFLAG_RD | CTLFLAG_LOCKED, &xg_userptr_gone_count, 0,
    "no-copy buffers whose memory was unmapped before the GPU saw it (issues 35, 54)");
SYSCTL_PROC(_debug, OID_AUTO, xegfx_hold, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, xegfx_hold_sysctl,
    "I", "panic unless reset to 0 within this many seconds (0 disarms)");
static int xegfx_log_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *);
SYSCTL_PROC(_debug, OID_AUTO, xegfx_log, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, xegfx_log_sysctl,
    "S", "the shim's console output (last 256 KiB)");
SYSCTL_STRING(_debug, OID_AUTO, xegfx_env, CTLFLAG_RW | CTLFLAG_LOCKED, xg_env, sizeof(xg_env),
    "tunables for the stages, name=value pairs");

static struct sysctl_oid *const gOids[] = {
	&sysctl__debug_xegfx_stage, &sysctl__debug_xegfx_results, &sysctl__debug_xegfx_fd, &sysctl__debug_xegfx_mem, &sysctl__debug_xegfx_running,
	&sysctl__debug_xegfx_progress, &sysctl__debug_xegfx_wdog, &sysctl__debug_xegfx_env, &sysctl__debug_xegfx_log,
	&sysctl__debug_xegfx_hold, &sysctl__debug_xegfx_userptr_ro, &sysctl__debug_xegfx_userptr_gone,
	&sysctl__debug_xegfx_stress,
	&sysctl__debug_xegfx_trace,
	&sysctl__debug_xegfx_spin,
	&sysctl__debug_xegfx_eb,
	&sysctl__debug_xegfx_pages, &sysctl__debug_xegfx_copies, &sysctl__debug_xegfx_threads, &sysctl__debug_xegfx_vm_chunk, &sysctl__debug_xegfx_vm_pool, &sysctl__debug_xegfx_vm_loose, &sysctl__debug_xegfx_vm_trace, &sysctl__debug_xegfx_vm_trace_bad, &sysctl__debug_xegfx_vm_trace_seen, &sysctl__debug_xegfx_vm_guard, &sysctl__debug_xegfx_aging, &sysctl__debug_xegfx_aging_raised, &sysctl__debug_xegfx_aging_spared, &sysctl__debug_xegfx_vm_kpages, &sysctl__debug_xegfx_hold_block, &sysctl__debug_xegfx_vm_stretch,
	&sysctl__debug_xegfx_pm, &sysctl__debug_xegfx_pm_test, &sysctl__debug_xegfx_pm_info, &sysctl__debug_xegfx_revive,
	&sysctl__debug_xegfx_busy, &sysctl__debug_xegfx_freq, &sysctl__debug_xegfx_freq_min, &sysctl__debug_xegfx_freq_max, &sysctl__debug_xegfx_freq_boost,
};

/* Linux's struct va_format, the argument of "%pV" */
struct xg_va_format {
	const char	*fmt;
	va_list		*va;
};

/*
 * vsnprintf that also expands Linux's "%pV" (a nested format and its va_list), which neither XNU's nor FreeBSD's
 * printf knows; drm prints most of its messages through it (N-225 logged "MCR Steering: 0x...V"). Every other
 * conversion goes to vsnprintf one at a time with its argument taken at the right width.
 */
/* a Linux pointer extension: %p followed by a letter */
static bool
xg_has_pext(const char *f)
{
	for (; *f; f++)
		if (f[0] == '%' && f[1] == 'p' && ((f[2] >= 'A' && f[2] <= 'Z') || (f[2] >= 'a' && f[2] <= 'z')))
			return true;
	return false;
}

static int
xg_fmt(char *out, size_t len, const char *fmt, va_list *ap)
{
	size_t o = 0;

	if (!xg_has_pext(fmt))
		return vsnprintf(out, len, fmt, *ap);
	for (const char *p = fmt; *p && o + 1 < len; ) {
		if (*p != '%') {
			out[o++] = *p++;
			continue;
		}
		const char *q = p + 1;
		char spec[32];
		int lng = 0, n = 0;

		while (*q && strchr("-+ #0", *q))
			q++;
		while (*q == '*' || (*q >= '0' && *q <= '9') || *q == '.')
			q++;
		while (*q && strchr("hlqjzt", *q)) {
			if (*q == 'l' || *q == 'q' || *q == 'j' || *q == 'z' || *q == 't')
				lng++;
			q++;
		}
		if (!*q)
			break;
		if (q[0] == 'p' && q[1] == 'e') {	/* an ERR_PTR, printed as its errno */
			n = snprintf(out + o, len - o, "%ld", (long)(intptr_t)va_arg(*ap, void *));
			p = q + 2;
		} else if (q[0] == 'p' && ((q[1] >= 'A' && q[1] <= 'Z') || (q[1] >= 'a' && q[1] <= 'z')) && q[1] != 'V') {
			/* other Linux pointer extensions (%ps, %ph, %pI4...): the pointer, and skip the letters */
			n = snprintf(out + o, len - o, "%p", va_arg(*ap, void *));
			p = q + 1;
			while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))
				p++;
		} else if (q[0] == 'p' && q[1] == 'V') {
			struct xg_va_format *vf = va_arg(*ap, struct xg_va_format *);
			va_list inner;
			va_copy(inner, *vf->va);
			n = xg_fmt(out + o, len - o, vf->fmt, &inner);
			va_end(inner);
			p = q + 2;
		} else {
			size_t sl = MIN((size_t)(q - p + 1), sizeof(spec) - 1);
			memcpy(spec, p, sl);
			spec[sl] = 0;
			if (strchr(spec, '*'))	/* width or precision from the arguments: rare in drm, print it plainly */
				n = snprintf(out + o, len - o, "%s", spec);
			else if (*q == '%')
				n = snprintf(out + o, len - o, "%%");
			else if (*q == 's')
				n = snprintf(out + o, len - o, spec, va_arg(*ap, const char *));
			else if (*q == 'p')
				n = snprintf(out + o, len - o, spec, va_arg(*ap, void *));
			else if (*q == 'c')
				n = snprintf(out + o, len - o, spec, va_arg(*ap, int));
			else if (lng)
				n = snprintf(out + o, len - o, spec, va_arg(*ap, long long));
			else
				n = snprintf(out + o, len - o, spec, va_arg(*ap, int));
			p = q + 1;
		}
		if (n > 0)
			o = MIN(o + (size_t)n, len - 1);
	}
	out[o] = 0;
	return (int)o;
}

/* vsnprintf for the FreeBSD and Linux code (xg_bsdnames.h). Like vsnprintf it returns the full length even when
 * out is NULL or short, since drm sizes buffers with snprintf(NULL, 0, ...) */
extern "C" int
xg_vsnprintf(char *out, size_t len, const char *fmt, va_list ap)
{
	static char scratch[2048];
	va_list aq;
	int n;

	/* as FreeBSD's kvprintf: lkpi_pci_get_class names a kobject after a driverless device, whose nameunit is NULL */
	if (fmt == nullptr)
		fmt = "(fmt null)";
	va_copy(aq, ap);
	if (!xg_has_pext(fmt)) {
		n = vsnprintf(out, len, fmt, aq);
	} else if (out == nullptr || len == 0) {
		n = xg_fmt(scratch, sizeof(scratch), fmt, &aq);	/* length only; racy scratch is fine for a count */
	} else {
		n = xg_fmt(out, len, fmt, &aq);
	}
	va_end(aq);
	return n;
}

extern "C" int
xg_snprintf(char *out, size_t len, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = xg_vsnprintf(out, len, fmt, ap);
	va_end(ap);
	return n;
}

extern "C" int
xg_vprintf(const char *fmt, va_list ap)
{
	char buf[512];
	va_list aq;
	int n;

	va_copy(aq, ap);
	n = xg_fmt(buf, sizeof(buf), fmt, &aq);
	va_end(aq);
	if (gLogLock && n > 0) {
		size_t l = MIN((size_t)n, sizeof(buf) - 1);
		IOInterruptState is = IOSimpleLockLockDisableInterrupt(gLogLock);
		if (gLogLen + l > sizeof(gLog)) {
			size_t drop = gLogLen + l - sizeof(gLog) + sizeof(gLog) / 4;
			memmove(gLog, gLog + drop, gLogLen - drop);
			gLogLen -= drop;
		}
		memcpy(gLog + gLogLen, buf, l);
		gLogLen += l;
		if (l > 1) {
			size_t have = strlen(gLast), c = MIN(l, sizeof(gLast) - 1);
			if (have + c >= sizeof(gLast)) {
				size_t drop = have + c - (sizeof(gLast) - 1);
				memmove(gLast, gLast + drop, have - drop + 1);
				have -= drop;
			}
			memcpy(gLast + have, buf, c);
			gLast[have + c] = 0;
			gLastSeq++;
		}
		IOSimpleLockUnlockEnableInterrupt(gLogLock, is);
	}
	return printf("%s", buf);
}

extern "C" int
xg_printf(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = xg_vprintf(fmt, ap);
	va_end(ap);
	return n;
}

static int
xegfx_log_sysctl(struct sysctl_oid *, void *, int, struct sysctl_req *req)
{
	static char snap[sizeof(gLog)];
	size_t n;

	IOLockLock(gSnapLock);	/* one reader at a time owns the snapshot; not the stage lock, a stage holds that */
	IOInterruptState is = IOSimpleLockLockDisableInterrupt(gLogLock);
	n = gLogLen;
	memcpy(snap, gLog, n);
	IOSimpleLockUnlockEnableInterrupt(gLogLock, is);
	int err = SYSCTL_OUT(req, snap, n);
	IOLockUnlock(gSnapLock);
	return err;
}

extern "C" void
xg_unimpl(const char *name)
{
	panic("XeGfx: %s is not implemented yet", name);
}

extern "C" kern_return_t
_start(kmod_info_t *ki, void *)
{
	gKextBase = ki ? ki->address : 0;
	gIrqoffCall = thread_call_allocate(xg_irqoff_check, nullptr);
	gStageLock = IOLockAlloc();
	gLogLock = IOSimpleLockAlloc();
	gSnapLock = IOLockAlloc();
	gWdogCall = thread_call_allocate(xg_wdog_fire, nullptr);
	gHoldCall = thread_call_allocate(xg_hold_fire, nullptr);
	gTraceCall = thread_call_allocate(xg_trace_fire, nullptr);
	if (!gStageLock || !gWdogCall || !gHoldCall || !gTraceCall || !gLogLock || !gSnapLock)
		return KERN_FAILURE;
	/*
	 * i915 stays off the display until XeGfx owns it, and gets the GuC explicitly: drm-kmod leaves enable_guc at -1 on
	 * FreeBSD ("GuC is known to be broken"), which on Meteor/Arrow Lake means no submission at all and a wedged GT
	 * (Legion N-225 to N-227). The guard can override both per experiment.
	 */
	strlcpy(xg_env, "compat.linuxkpi.i915_disable_display=1 compat.linuxkpi.i915_enable_guc=3", sizeof(xg_env));
	for (auto *o : gOids)
		sysctl_register_oid(o);
	IOService::publishResource("XeGfxArm");
	return KERN_SUCCESS;
}

extern "C" kern_return_t
_stop(kmod_info_t *, void *)
{
	if (gStage > 0)
		return KERN_FAILURE;	/* no teardown yet */
	for (auto *o : gOids)
		sysctl_unregister_oid(o);
	thread_call_free(gWdogCall);
	thread_call_cancel(gHoldCall);
	thread_call_free(gHoldCall);
	thread_call_cancel(gTraceCall);
	thread_call_free(gTraceCall);
	IOLockFree(gStageLock);
	IOSimpleLockFree(gLogLock);
	IOLockFree(gSnapLock);
	return KERN_SUCCESS;
}
