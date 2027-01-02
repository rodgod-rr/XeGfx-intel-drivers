// XeGfxIntelFramebuffer: Apple's IONDRVFramebuffer under a class name with "Intel" in it. CoreDisplay picks the GPU
// vendor from the IOFramebuffer class name, and IONDRVFramebuffer reads as no vendor, which turns IOPresentment off
// for WindowServer (I-108). Lives in the AuxKC because IONDRVSupport is in the system collection.
// <wtl> fork: nvgfx | author: watchthelight </wtl>
#include <IOKit/ndrvsupport/IONDRVFramebuffer.h>
#include <IOKit/ndrvsupport/IOMacOSVideo.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSData.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <mach/mach_time.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>

#include "xefb_colour.h"
#include "xifb_vblrest.h"
#include "xifb_vblclock.h"
#include "xifb_cdclk.h"
#include "xifb_guard.h"
#include "../../shim/src/xnu/xg_guard.h"
#include "xifb_dc13.h"
#include "xefb_hdmi_present.h"
#include "xefb_hdmi_profile.h"
#include "xefb_hdmi_review.h"
#include "xefb_hdmi_power_guard.h"
#include "xefb_hdmi_hpd_irq.h"
#include "xefb_hdmi_gop_snapshot.h"
#include "xefb_hdmi_modeswitch.h"
#include "xefb_hdmi_native.h"
#include "../../shim/include/xg_d3.h"
#define XIFBLOG(fmt, ...) IOLog("XeGfxIntelFB: " fmt "\n", ##__VA_ARGS__)

// Boot guard as in NMIntelFB: each start counts in NVRAM, 120 s of uptime after start clears it, and two counted starts
// in a row make probe decline so IONDRVFramebuffer drives the panel again; one retry follows by itself (xifb_guard.h). Boot-arg -xeintelfboff declines always.
#define XIFB_GUARD_VAR "xeintelfb-starts"
// About This Mac shows "model" followed by the VRAM size; name the chip generation and graphics architecture
static const char *xifbModelName(uint16_t dev)
{
    switch (dev) {
    case 0xa78b: return "Intel Raptor Lake UHD";
    case 0x7d67: case 0x7d41: return "Intel Arrow Lake Xe-LPG";
    case 0x7d51: case 0x7dd1: return "Intel Arrow Lake Xe-LPG+";
    case 0x7d40: case 0x7d45: case 0x7d55: case 0x7dd5: return "Intel Meteor Lake Xe-LPG";
    default: return "Intel Xe Graphics";
    }
}
static unsigned xifbGuardStarts(IORegistryEntry *o, const char *var = XIFB_GUARD_VAR)
{
    OSObject *v = o->copyProperty(var); OSData *d = OSDynamicCast(OSData, v);
    unsigned n = (d && d->getLength() >= 1) ? *(const unsigned char *)d->getBytesNoCopy() : 0;
    if (v) v->release();
    return n;
}
static bool xifbGuardTripped()
{
    IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return false;
    bool t = xifbGuardOff(xifbGuardStarts(o)); o->release(); return t;
}
// XeGfx declines this boot because of its own count (xegfx-boot-starts, xg_kext.cpp). The count is this boot's when XeGfx's service is
// already on the GPU: it is attached before it counts, so read the count first
static bool xifbNoXeGfx(IOService *gpu)
{
    IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return false;
    const unsigned n = xifbGuardStarts(o, "xegfx-boot-starts"); o->release();
    if (!xg_guard_off(n)) return false;
    bool runs = false;
    if (OSIterator *it = gpu->getClientIterator()) { while (OSObject *c = it->getNextObject()) runs |= c->metaCast("XeGfxBoot") != nullptr; it->release(); }
    return !runs;
}
// 120 s after probe declined: the next boot gets the one retry, if it was not used yet
static void xifbGuardQuiet()
{
    IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return;
    const unsigned n = xifbGuardStarts(o), r = xifbGuardAfterQuietBoot(n); unsigned char v = (unsigned char)r;
    if (r == n) XIFBLOG("boot guard: the retry failed too, off until " XIFB_GUARD_VAR " is cleared");
    else if (OSData *d = OSData::withBytes(&v, 1)) { if (o->setProperty(XIFB_GUARD_VAR, d)) XIFBLOG("boot guard: the next boot tries once more"); d->release(); }
    o->release();
}
static void xifbGuardCount()
{
    IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return;
    unsigned char n = (unsigned char)xifbGuardAfterStart(xifbGuardStarts(o));
    if (OSData *d = OSData::withBytes(&n, 1)) { if (o->setProperty(XIFB_GUARD_VAR, d)) XIFBLOG("boot guard: start %u%s without WindowServer so far (off after 2)", n & 0x7fu, n & XIFB_GUARD_RETRY ? " (retry)" : ""); d->release(); }
    o->release();
}
static void xifbGuardClear()
{
    IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return;
    // removeProperty did not reach NVRAM (N-283); a zero count does, the same way the count itself is written
    // every start arms its own clear: a once-per-boot clear left a second start of the same boot counted (I-141)
    unsigned char z = 0;
    if (OSData *d = OSData::withBytes(&z, 1)) { if (o->setProperty(XIFB_GUARD_VAR, d)) XIFBLOG("boot guard cleared: still up 120 s after start"); d->release(); }
    o->release();
}

// kmutil places a kext in a kernel collection only with a _kmod_info symbol (Xcode generates it; this build does not)
#include <mach/kmod.h>
extern "C" kern_return_t _start(kmod_info_t *ki, void *d); extern "C" kern_return_t _stop(kmod_info_t *ki, void *d);
extern "C" { KMOD_EXPLICIT_DECL(org.watchthelight.XeGfxIntelFB, "0.15", _start, _stop) }
extern "C" kern_return_t _start(kmod_info_t *ki, void *d) { return KERN_SUCCESS; }
extern "C" kern_return_t _stop(kmod_info_t *ki, void *d)  { return KERN_SUCCESS; }


// The panel's EDID over the eDP AUX channel (AUX A, display version 14 layout), which the firmware left powered for
// its own modeset. Without it macOS sees "Unknown Display" and none of the panel's overrides (name, HiDPI sizes) apply.
static uint32_t gAux = 0x64010;                                      // another port's for a monitor (xifb_ext.h); the data follow it
#define XIFB_AUX_CTL  gAux
#define XIFB_AUX_DATA (gAux + 4)
static volatile uint32_t *gRegs;
static uint32_t xr(uint32_t o) { return gRegs[o / 4]; }
static void xw(uint32_t o, uint32_t v) { gRegs[o / 4] = v; }
static int xifbAux(const uint8_t *tx, int ntx, uint8_t *rx, int nrx)
{
    for (int i = 0; i < 100 && (xr(XIFB_AUX_CTL) & (1u << 31)); i++) IODelay(100);
    if (xr(XIFB_AUX_CTL) & (1u << 31)) return -1;
    for (int i = 0; i < ntx; i += 4) {
        uint32_t v = 0;
        for (int j = 0; j < 4 && i + j < ntx; j++) v |= (uint32_t)tx[i + j] << (24 - 8 * j);
        xw(XIFB_AUX_DATA + i, v);
    }
    // send busy, done, irq, timeout/receive error clears, max timeout, size, sync pulses 18 and 32, power request kept
    uint32_t ctl = (1u << 31) | (1u << 30) | (1u << 29) | (1u << 28) | (3u << 26) | (1u << 25) | ((uint32_t)ntx << 20) |
                   ((18u - 1) << 5) | (32u - 1) | (1u << 19);
    xw(XIFB_AUX_CTL, ctl);
    uint32_t st = 0;
    for (int i = 0; i < 200; i++) { st = xr(XIFB_AUX_CTL); if (!(st & (1u << 31))) break; IODelay(50); }
    xw(XIFB_AUX_CTL, st | (1u << 30) | (1u << 28) | (1u << 25));
    if ((st & (1u << 31)) || (st & ((1u << 28) | (1u << 25)))) return -1;
    int n = (st >> 20) & 0x1f; if (n > nrx) n = nrx;
    for (int i = 0; i < n; i++) rx[i] = (uint8_t)(xr(XIFB_AUX_DATA + (i & ~3)) >> (24 - 8 * (i & 3)));
    return n;
}
// one I2C-over-AUX transfer to the EDID address 0x50, retried while the sink defers
static int xifbI2c(uint8_t req, const uint8_t *data, int nd, uint8_t *rx, int nrx)
{
    uint8_t tx[20] = { (uint8_t)(req << 4), 0, 0x50, (uint8_t)(nd ? nd - 1 : (nrx > 1 ? nrx - 2 : 0)) };
    int ntx = (nd || nrx > 1) ? 4 : 3;
    for (int i = 0; i < nd; i++) tx[ntx++] = data[i];
    for (int t = 0; t < 7; t++) {
        int n = xifbAux(tx, ntx, rx, nrx);
        if (n >= 1 && !(rx[0] & 0xf0)) return n;
        IODelay(500);
    }
    return -1;
}
// one DPCD byte over native AUX; false when the sink does not acknowledge
static bool xifbDpcd(uint32_t addr, uint8_t *v, bool write)
{
    uint8_t tx[5] = { (uint8_t)((write ? 0x80 : 0x90) | (addr >> 16 & 0xf)), (uint8_t)(addr >> 8), (uint8_t)addr, 0, *v }, rx[2];
    for (int t = 0; t < 7; t++) {
        int n = xifbAux(tx, write ? 5 : 4, rx, write ? 1 : 2);
        if (n >= 1 && !(rx[0] & 0xf0)) { if (write) return true; if (n == 2) { *v = rx[1]; return true; } }
        IODelay(500);
    }
    return false;
}
// DPCD bytes in one read, up to 16
static bool xifbDpcdGet(uint32_t addr, uint8_t *b, int n)
{
    const uint8_t tx[4] = { (uint8_t)(0x90 | (addr >> 16 & 0xf)), (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(n - 1) }; uint8_t rx[17];
    if (n < 1 || n > 16) return false;
    for (int t = 0; t < 7; t++) {
        if (xifbAux(tx, 4, rx, n + 1) == n + 1 && !(rx[0] & 0xf0)) { bcopy(rx + 1, b, (size_t)n); return true; }
        IODelay(500);
    }
    return false;
}
// 1 to 5 DPCD bytes in one write
static bool xifbDpcdPut(uint32_t addr, const uint8_t *b, int n)
{
    uint8_t tx[9] = { (uint8_t)(0x80 | (addr >> 16 & 0xf)), (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(n - 1) }, rx[2];
    if (n < 1 || n > 5) return false;
    for (int i = 0; i < n; i++) tx[4 + i] = b[i];
    for (int t = 0; t < 7; t++) {
        if (xifbAux(tx, 4 + n, rx, 2) >= 1 && !(rx[0] & 0xf0)) return true;
        IODelay(500);
    }
    return false;
}
static bool xifbReadEdid(uint8_t *edid, int *len)
{
    uint8_t off = 0, rx[17];
    if (xifbI2c(0x4, &off, 1, rx, 1) < 1) return false;    // write, middle of transaction: offset 0
    int want = 128;
    for (int pos = 0; pos < want; pos += 16) {
        if (xifbI2c(0x5, nullptr, 0, rx, 17) != 17) return false;
        bcopy(rx + 1, edid + pos, 16);
        if (pos == 112) want = edid[126] ? 256 : 128;       // base block plus at most one extension (no segment pointer)
    }
    xifbI2c(0x1, nullptr, 0, rx, 1);                        // stop
    static const uint8_t hdr[8] = { 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0 };
    if (memcmp(edid, hdr, 8)) return false;
    for (int b = 0; b < want; b += 128) { uint8_t c = 0; for (int i = 0; i < 128; i++) c += edid[b + i]; if (c) return false; }
    *len = want;
    return true;
}
#include "xifb_vbt.h"
#include "xifb_wm.h"
#include "xifb_why.h"
#include "xifb_again.h"
#include "xifb_ext.h"
#include "xifb_auxbl.h"
#include "xifb_blkeep.h"
#include "xifb_mux.h"
#include "xifb_mux_acpi.h"
#include "dmc/xifb_dmc_adls.h"   // adls_dmc_ver2_01.bin, which i915 uses for Alder and Raptor Lake-S

// DMC firmware per GPU, as i915 picks it (intel_dmc_init). Display 12 only so far: event handlers 8, main DMC only.
// i915 also writes the pipe A DMC program on these, with its events off; it stays inactive, so it is left out here.
struct XifbDmcFw { const uint32_t *prog; uint32_t words, start, version; const uint32_t (*mmio)[2]; uint32_t mmios; };
static const XifbDmcFw xifbDmcAdls = { xifbDmc_adls_prog, sizeof xifbDmc_adls_prog / 4, xifbDmc_adls_start,
                                       xifbDmc_adls_version, xifbDmc_adls_mmio, sizeof xifbDmc_adls_mmio / 8 };
static const XifbDmcFw *xifbDmcFw(uint16_t dev) {
    const uint16_t d = dev & 0xfff0;
    if (d == 0x4680 || d == 0x4690 || d == 0xa780) return &xifbDmcAdls;   // ADL-S, RPL-S (IS_ALDERLAKE_S in i915)
    return nullptr;
}
#include "../XeGfxAGDC/nvrm-agdc-k5.h"   // the timing record XeGfxAGDC reads from this framebuffer ("NVRMTiming")

// pipe A's frame counter over about half a second: the refresh rate the firmware's mode runs at, in 16.16
// the frame pipe A is in and when it began, with both clocks at one moment (xifb_vblclock.h)
static XifbStamp xifbStampNow()
{
    XifbStamp s; uint64_t a = 0, b = 0, best = ~0ull;
    for (int i = 0; i < 8; i++) { s.frame = xr(0x70040); s.at = xr(0x70048); if (xr(0x70040) == s.frame) break; }
    for (int i = 0; i < 8; i++) {                                          // the closest of a few: something may come between two reads
        a = mach_absolute_time(); const uint32_t c = xr(0x44070); b = mach_absolute_time();
        if (b - a < best) { best = b - a; s.clock = c; absolutetime_to_nanoseconds(a + (b - a) / 2, &s.ns); }
    }
    return s;
}
static uint32_t xifbMeasureHz(XifbStamp *from = nullptr, XifbStamp *to = nullptr)
{
    const uint32_t fc = 0x70040;
    uint32_t a = xr(fc), b = a;
    for (int i = 0; i < 100 && (b = xr(fc)) == a; i++) IODelay(500);
    if (b == a) return 0;
    uint64_t t0 = mach_absolute_time(); if (from) *from = xifbStampNow(); IOSleep(500);
    // up to 50 ms for the next frame: 10 ms ended between two frames below 100 Hz and read up to 3 % low (issue #1: 58.48 on 60)
    uint32_t c = xr(fc); for (int i = 0; i < 500 && xr(fc) == c; i++) IODelay(100);
    uint64_t t1 = mach_absolute_time(), ns; absolutetime_to_nanoseconds(t1 - t0, &ns);
    uint32_t frames = xr(fc) - b; if (to) *to = xifbStampNow();
    return ns ? (uint32_t)(((uint64_t)frames << 16) * 1000000000ull / ns) : 0;
}
// the chosen detailed timing as the record AGDC answers kAGDCLinkConfig from: what this panel says about itself
static bool xifbTimingRecord(const uint8_t *d, uint32_t *t)
{
    uint32_t clk = (d[0] | d[1] << 8) * 10000u;
    if (!clk) return false;                                                // a text or range descriptor
    uint32_t ha = d[2] | (d[4] & 0xf0) << 4, hb = d[3] | (d[4] & 0x0f) << 8;
    uint32_t va = d[5] | (d[7] & 0xf0) << 4, vb = d[6] | (d[7] & 0x0f) << 8;
    uint32_t hso = d[8] | (d[11] & 0xc0) << 2, hsw = d[9] | (d[11] & 0x30) << 4;
    uint32_t vso = d[10] >> 4 | (d[11] & 0x0c) << 2, vsw = (d[10] & 0x0f) | (d[11] & 0x03) << 4;
    if (!(ha + hb) || !(va + vb)) return false;
    const bool separate = (d[17] & 0x18) == 0x18;
    t[NVK5_T_TAG] = NVK5_TIMING_TAG; t[NVK5_T_PCLK] = clk;
    t[NVK5_T_HVIS] = ha; t[NVK5_T_HSS] = ha + hso; t[NVK5_T_HSE] = ha + hso + hsw; t[NVK5_T_HTOT] = ha + hb;
    t[NVK5_T_VVIS] = va; t[NVK5_T_VSS] = va + vso; t[NVK5_T_VSE] = va + vso + vsw; t[NVK5_T_VTOT] = va + vb;
    t[NVK5_T_REFRESH_MHZ] = (uint32_t)((uint64_t)clk * 1000 / ((uint64_t)(ha + hb) * (va + vb)));
    t[NVK5_T_HSYNCPOS] = separate && (d[17] & 0x02); t[NVK5_T_VSYNCPOS] = separate && (d[17] & 0x04);
    return true;
}
// The same record from a DisplayID detailed timing: type I (clock in 10 kHz) or type VII (1 kHz), 20 bytes, every field
// stored minus one (drm_edid.c, drm_mode_displayid_detailed). Reading these is upstream PR #38's idea.
static bool xifbDidRecord(const uint8_t *d, uint32_t unit, uint32_t *t)
{
    auto w = [&](int o) { return (uint32_t)(d[o] | (d[o + 1] & 0x7f) << 8) + 1; };
    const uint64_t clk = (uint64_t)((d[0] | d[1] << 8 | d[2] << 16) + 1) * unit;
    const uint32_t ha = w(4), hb = w(6), hso = w(8), hsw = w(10), va = w(12), vb = w(14), vso = w(16), vsw = w(18);
    if (clk > 0xffffffffull) return false;
    t[NVK5_T_TAG] = NVK5_TIMING_TAG; t[NVK5_T_PCLK] = (uint32_t)clk;
    t[NVK5_T_HVIS] = ha; t[NVK5_T_HSS] = ha + hso; t[NVK5_T_HSE] = ha + hso + hsw; t[NVK5_T_HTOT] = ha + hb;
    t[NVK5_T_VVIS] = va; t[NVK5_T_VSS] = va + vso; t[NVK5_T_VSE] = va + vso + vsw; t[NVK5_T_VTOT] = va + vb;
    t[NVK5_T_REFRESH_MHZ] = (uint32_t)(clk * 1000 / ((uint64_t)(ha + hb) * (va + vb)));
    t[NVK5_T_HSYNCPOS] = d[9] >> 7; t[NVK5_T_VSYNCPOS] = d[17] >> 7;
    return true;
}
// The panel's own timing for the mode that is running, and its exact refresh in 16.16. Best first: the totals transcoder A
// counts (then the measured rate may be 5 % off), the same visible size, any other size; the last two within 2 %, and with
// the pipe running they give only the rate: *found is false and the record comes from the pipe. Without any, the measured rate.
static uint32_t xifbSnapHz(const uint8_t *e, int len, uint32_t meas, uint32_t *t, bool *found)
{
    const bool on = (xr(0x70008) & (1u << 31)) != 0;
    const uint32_t h = on ? xr(0x60000) : 0, v = on ? xr(0x6000c) : 0;
    const uint32_t pha = (h & 0x1fff) + 1, pht = (h >> 16 & 0x1fff) + 1, pva = (v & 0x1fff) + 1, pvt = (v >> 16 & 0x1fff) + 1;
    uint32_t best = meas, bd = ~0u; int bc = 3;
    auto take = [&](const uint32_t *r) {
        if (nvk5_timing_bad(r, NVK5_TIMING_WORDS * sizeof(uint32_t))) return;
        const uint32_t hz = (uint32_t)(((uint64_t)r[NVK5_T_PCLK] << 16) / ((uint64_t)r[NVK5_T_HTOT] * r[NVK5_T_VTOT]));
        const uint32_t d = hz > meas ? hz - meas : meas - hz;
        const bool size = on && r[NVK5_T_HVIS] == pha && r[NVK5_T_VVIS] == pva;
        const int c = size && r[NVK5_T_HTOT] == pht && r[NVK5_T_VTOT] == pvt ? 0 : size ? 1 : 2;
        if (meas && d > meas / (c ? 50 : 20)) return;
        if (c > bc || (c == bc && d >= bd)) return;
        bc = c; bd = d; best = hz; bcopy(r, t, NVK5_TIMING_WORDS * sizeof(uint32_t));
    };
    uint32_t r[NVK5_TIMING_WORDS] = {};
    for (int i = 0; i < 4; i++) if (xifbTimingRecord(e + 54 + 18 * i, r)) take(r);
    if (len >= 256 && e[128] == 0x02)
        for (int o = e[130]; o >= 4 && o + 18 <= 127; o += 18) if (xifbTimingRecord(e + 128 + o, r)) take(r);
    if (len >= 256 && e[128] == 0x70) {
        const uint8_t *b = e + 128;                                        // section header at 1, data blocks from 5
        const int last = 5 + b[2] < 127 ? 5 + b[2] : 127;
        for (int p = 5; p + 3 <= last; p += 3 + b[p + 2]) {
            if (b[p] != 0x03 && b[p] != 0x22) continue;
            const int end = p + 3 + b[p + 2] < last ? p + 3 + b[p + 2] : last;
            for (int q = p + 3; q + 20 <= end; q += 20) if (xifbDidRecord(b + q, b[p] == 0x03 ? 10000u : 1000u, r)) take(r);
        }
    }
    // the record must be what the pipe runs: the G15 lists 60 Hz with 1144 lines and reaches it with 2288 at the 120 Hz clock
    *found = bc == 0 || (!on && bc < 3);
    return best;
}
// The panel's size in mm: a detailed timing carries it exactly, the basic block only in whole cm. A detailed size more than
// 20 mm away from the basic one is not in mm and is ignored (upstream PR #41).
static bool xifbSizeMm(const uint8_t *e, int len, uint32_t *w, uint32_t *h)
{
    if (len < 128) return false;
    const uint32_t bw = e[21] * 10u, bh = e[22] * 10u;
    auto far = [](uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) > 20; };
    for (int i = 0; i < 4; i++) {
        const uint8_t *d = e + 54 + 18 * i;
        if (!(d[0] | d[1])) continue;
        const uint32_t mw = d[12] | (d[14] & 0xf0u) << 4, mh = d[13] | (d[14] & 0x0fu) << 8;
        if (mw < 60 || mh < 60 || (bw && bh && (far(mw, bw) || far(mh, bh)))) continue;
        *w = mw; *h = mh; return true;
    }
    *w = bw; *h = bh;
    return bw && bh;
}
// The same record from what transcoder A is running, for a panel whose EDID has no detailed timing within 2 % of the
// measured rate (an ADL-P panel measured 58.48 Hz with no match, issue #1): without a record XeGfxAGDC cannot answer
// CoreDisplay's link query and WindowServer never presents. The pixel clock comes from the measured rate.
static bool xifbTimingFromPipe(uint32_t meas, uint32_t *t)
{
    if (!meas || !(xr(0x70008) & (1u << 31))) return false;               // TRANSCONF A enabled
    const uint32_t h = xr(0x60000), hs = xr(0x60008), v = xr(0x6000c), vs = xr(0x60014), func = xr(0x60400);
    const uint32_t ha = (h & 0x1fff) + 1, ht = (h >> 16 & 0x1fff) + 1, hss = (hs & 0x1fff) + 1, hse = (hs >> 16 & 0x1fff) + 1;
    const uint32_t va = (v & 0x1fff) + 1, vt = (v >> 16 & 0x1fff) + 1, vss = (vs & 0x1fff) + 1, vse = (vs >> 16 & 0x1fff) + 1;
    const uint64_t clk = ((uint64_t)meas * ht * vt) >> 16;
    if (!clk || clk > 0xffffffffull) return false;
    t[NVK5_T_TAG] = NVK5_TIMING_TAG; t[NVK5_T_PCLK] = (uint32_t)clk;
    t[NVK5_T_HVIS] = ha; t[NVK5_T_HSS] = hss; t[NVK5_T_HSE] = hse; t[NVK5_T_HTOT] = ht;
    t[NVK5_T_VVIS] = va; t[NVK5_T_VSS] = vss; t[NVK5_T_VSE] = vse; t[NVK5_T_VTOT] = vt;
    t[NVK5_T_REFRESH_MHZ] = (uint32_t)(((uint64_t)meas * 1000) >> 16);
    t[NVK5_T_HSYNCPOS] = (func >> 16) & 1; t[NVK5_T_VSYNCPOS] = (func >> 17) & 1;        // TRANS_DDI_PHSYNC / PVSYNC
    return nvk5_timing_bad(t, NVK5_TIMING_WORDS * sizeof(uint32_t)) == 0;
}


// Hardware cursor on pipe A's cursor plane. Without one IOFramebuffer draws a software cursor, every move damages a
// rect around it, and WindowServer recomposites blurred window backdrops there (the I-119 square).
// The GOP maps a GGTT block for its framebuffer (0xff000000 on the Legion, 0xff600000 on another laptop's firmware, so
// the address is read from PLANE_SURF, not assumed). Our 128 pages at XIFB_CUR_GGTT lie in i915's reserved top of GGTT, so
// pointing them at our own pages leaves everything else alone as long as the GOP block ends below them (curArm checks).
#define XIFB_CUR_DIM   256u
#define XIFB_CUR_GGTT  0xfff60000u
#define XIFB_CUR_BYTES (2u * XIFB_CUR_DIM * XIFB_CUR_DIM * 4u)   // two 256x256 images
#define XIFB_CUR_LIVE  0x700acu                       // CUR_SURFLIVE: the address the display is reading
#define XIFB_CUR_SLOT  (XIFB_CUR_DIM * XIFB_CUR_DIM * 4u)
#define XIFB_GSM       0x800000u                     // GGTT PTEs in BAR0
#define XIFB_CUR_CTL   0x70080
#define XIFB_CUR_BASE  0x70084
#define XIFB_CUR_POS   0x70088
#define XIFB_CUR_WM0   0x70140
#define XIFB_CUR_SAGV  0x70158
#define XIFB_CUR_BUF   0x7017c
#define XIFB_P1_BUF    0x7027c
#define XIFB_GAMMA_MODE 0x4a480                      // bit 31 linearization, bit 30 gamma, 1:0 = 1: 1024 entries of 10 bits
#define XIFB_PAL_INDEX  0x4a400                      // bit 15 auto-increment; data at +4
#define XIFB_PAL_MAX    0x4a410                      // gamma above 1.0: three groups of r, g, b at +0, +0x10, +0x20
#define XIFB_PRE_INDEX  0x4a484                      // bit 10 auto-increment; data at +4
#define XIFB_CSC_COEFF  0x49010                      // six registers, then before-offsets at +0x20 and after-offsets at +0x30
#define XIFB_CSC_MODE   0x49028                      // bit 31: matrix on
#define XIFB_P1_SURF   0x7019c
// PLANE_CTL_1_A, PLANE_STRIDE_1_A and PLANE_SIZE_1_A (i915 intel_display_regs.h; same offsets as REG_PLANE_*_1A in
// shim/include/xg_fbreloc.h). Used only to find where the firmware framebuffer ends.
#define XIFB_P1_CTL    0x70180
#define XIFB_P1_STRIDE 0x70188
#define XIFB_P1_SIZE   0x70190

// Panel backlight: the PCH PWM that i915 drives on Cannon Point and later (cnp_set_backlight). The GOP leaves it
// running at the VBT's frequency, so only the duty cycle is written here. macOS does the rest by itself once the
// framebuffer says it has a built-in LCD: IOGraphics attaches AppleBacklightDisplay, and AppleBacklight's panel
// handler (matched on the PNLF ACPI device) talks to the framebuffer through the 'bklt' and 'bksv' attributes.
// Brightness keys, the Displays slider and dimming all go through that.
#define XIFB_BL_CTL     0xc8250                      // bit 31: PWM enabled; period at +4, duty at +8
#define XIFB_BL_STEP    0x100                        // a second controller on Ice Point and later PCHs
#define XIFB_BL_MAX     0xffffu                      // AppleBacklight keeps its level table in 16 bits
#define XIFB_ATTR_BKLT  0x626b6c74u                  // 'bklt'
#define XIFB_ATTR_BKSV  0x626b7376u                  // 'bksv'

// AppleIntelPanelA looks its level curve up as "F<_UID of PNLF>T<EDID product>" in its ApplePanels table, which lists
// Apple's own panels. Any other panel falls to the 8 byte "Default" entry, and there AppleIntelPanel::setDisplay (180.12)
// hands a null object to its ApplePanel dictionary and returns false: no "brightness" parameter, so no slider and dead
// keys. The entry has to exist before that lookup, and 'bklt' is asked just before it. This is WhateverGreen's generic
// 16 bit curve for PNLF _UID 19 (kern_weg.cpp, BSD-3-Clause, acidanthera; see NOTICE): a count, then 17 levels. Its lowest level was 0, which is also what macOS sends to switch the
// panel off, so the slider's bottom went dark; it is 1 here, and blDuty() turns 1 into the panel's own minimum.
static const uint8_t xifbBlCurve[] = {
    0x00, 0x11, 0x00, 0x01, 0x02, 0x8f, 0x03, 0x53, 0x04, 0x5a, 0x05, 0xa1, 0x07, 0xae, 0x0a, 0x3d, 0x0e, 0x14,
    0x13, 0x74, 0x1a, 0x5e, 0x24, 0x18, 0x31, 0xa9, 0x44, 0x59, 0x5e, 0x76, 0x83, 0x11, 0xb6, 0xc7, 0xff, 0x7b };

// Display modes. The boot NDRV knows one, the firmware's. Two things can change without a modeset, both latched at the
// vertical blank, so this file offers them as modes of its own:
//  - refresh rates inside the EDID's range, by moving only the vertical total at the same pixel clock and line rate
//    (i915's LRR path, intel_set_transcoder_timings_lrr, display 12 and later);
//  - smaller desktops of the panel's shape, read by plane 1 from the same memory with the same pitch and enlarged to the
//    panel by pipe A's first scaler (i915's skl_pfit_enable).
//  - with xeintelfbhidpi=1, larger desktops, which the same scaler shrinks to the panel, for macOS to draw at 2x. They
//    need more memory than the firmware's framebuffer has, a faster display clock and their own watermarks (hidpiSetup).
// Boot-arg -xeintelfbnomodes leaves only the firmware's mode.
#define XIFB_MODE_ID    0x2000                       // ours: XIFB_MODE_ID + size * 16 + rate
#define XIFB_MAX_SIZES  10
#define XIFB_MAX_RATES  4
#define XIFB_HTOTAL     0x60000
#define XIFB_VTOTAL     0x6000c
#define XIFB_VBLANK     0x60010
#define XIFB_PIPESRC    0x6001c
#define XIFB_VRR_CTL    0x60420
#define XIFB_PSR_CTL    0x60800
#define XIFB_PSR2_CTL   0x60900
#define XIFB_SCANLINE   0x70000
#define XIFB_TRANSCONF  0x70008
#define XIFB_P1_OFFSET  0x701a4
#define XIFB_PS_POS     0x68170
#define XIFB_PS_SIZE    0x68174
#define XIFB_PS_CTRL    0x68180
#define XIFB_PS_VPHASE  0x68188
#define XIFB_PS_HPHASE  0x68194
#define XIFB_PS2_CTRL   0x68280
#define XIFB_PIPE_ARB   0x70028
#define XIFB_CHICKEN    0x70038
// debug.xefb_scaler_fix (boot-arg xeintelfbscalerfix=<n>), display 13 only (Alder/Raptor Lake-P), 7 by default: settings i915
// makes for every pipe there and the firmware may not, tried while the scaler enlarges the picture (issue 6: the lines slip
// further to the right down the screen; confirmed on 46a6, where the firmware had 2 and 4 already). They apply at the next change of size and are put back in the panel's own size.
//   1  underrun recovery off (icl_set_pipe_chicken)
//   2  the pipe uses the programmed memory slots (Wa_22012358565)
//   4  one more slot for plane 1, as for any 32-bit picture (adlp_plane_ctl_arb_slots)
#define XIFB_FIX_RECOVERY 1
#define XIFB_FIX_PIPE_ARB 2
#define XIFB_FIX_SLOTS    4
// the scaler's initial phase for one axis (skl_scaler_calc_phase, sub 1)
static uint32_t xifbPhase(uint32_t src, uint32_t dst)
{
    const int32_t ph = -0x8000 + (int32_t)(((uint64_t)src << 16) / dst / 2);
    return ph < 0 ? (((uint32_t)(0x10000 + ph) >> 2) & 0xfffeu) : ((((uint32_t)ph >> 2) & 0xfffeu) | 1u);
}

// Screen power. debug.xefb_power, and the same bits at boot in xeintelfbpower=<n>; 0, the default, leaves the panel as
// the firmware set it. debug.xefb_power_info shows what was computed and what the hardware holds.
//   bit 0      watermark levels above 0, without which the memory cannot sleep while the screen is lit (xifb_wm.h)
//   bits 1, 2  two settings i915 makes when it starts a display of version 12 (12 and 13 for bit 2). Its display code is off
//              here and the firmware does not make them: the display's "memory up" override off (Wa_14013723622), and how it
//              answers the package's sleep requests (Wa_14011508470)
//   bit 3      load the display microcontroller (DMC) firmware the way intel_dmc_load_program() does, with DC states left
//              off; clearing it turns the firmware's event handlers off again (intel_dmc_disable_program). Only for the
//              GPUs in xifbDmcFw below; elsewhere the bit is refused
//   bit 4      display 12: drop the driver's requests for power wells 2-5 when pipes B-D are off, last first, as
//              hsw_power_well_disable() does. The firmware's GOP leaves wells 1-4 requested on the G15; Apple's driver
//              keeps only well 1 for the internal panel on pipe A. Clearing the bit requests them again
//   bit 5      display 12: move plane 1 and our cursor from the second DBUF slice, where the GOP put them on the G15, to
//              the first, and power the second slice down (i915 gives a lone pipe A only the first slice, tgl_allowed_dbufs,
//              and powers unused slices off, gen9_dbuf_slices_update). Only when both sit exactly in the second slice and
//              the first is on; clearing the bit powers it up again and moves them back
//   bit 6      display 12 and 13: tell the power controller the display takes every memory point (QGV and PSF GV),
//              as icl_pcode_restrict_qgv_points() does with an empty mask when the watermarks allow SAGV. The GOP may
//              leave the memory pinned for its own display, and only a display driver lifts that. Clearing the bit
//              restricts it to the fastest point, i915's choice when SAGV cannot be used
//   bit 7      test only, live only: plane 1 and the cursor off (black screen, the pipe keeps running), to see whether
//              the display's memory reads hold the package. Back on by itself after XIFB_BLANK_S seconds, or by clearing it
//   bits 8-11  with bit 0: the highest level to allow, 0 for all that fit
#define XIFB_PW_WM       1u
#define XIFB_PW_MEMUP    2u
#define XIFB_PW_DCPR     4u
#define XIFB_PW_DMC      8u
#define XIFB_PW_WELLS    16u
#define XIFB_PW_DBUF     32u
#define XIFB_PW_QGV      64u
#define XIFB_PW_BLANK    128u
// bits 8-11: highest watermark level (see wmWrite)
#define XIFB_PW_PSR      0x1000u                     // panel self refresh (PSR1) on the eDP transcoder
#define XIFB_PW_DC5      0x2000u                     // display C-states up to DC5 (needs DMC, wells released, PSR)
#define XIFB_PW_DC6      0x4000u                     // up to DC6 (same needs)
#define XIFB_PW_DC       (XIFB_PW_DC5 | XIFB_PW_DC6)
// bit 15: while the display sleeps (IONDRVFramebuffer power state below 2: display sleep and system sleep), the eDP panel,
// its port, transcoder and PLL off, and on again with a new link training on the way back, in i915's order (display 12
// and 13, eDP on combo PHY port A). Without it only the backlight goes dark and the panel keeps showing the desktop.
// debug.xefb_panel_test=<s> does the same once while awake: off, <s> seconds (1-30), on.
#define XIFB_PW_PANEL    0x8000u
// bit 16 (with bit 15): during system sleep (IONDRVFramebuffer state 0) with the panel down, SOUTH_CHICKEN1 bit 7
// (SBCLK_RUN_REFCLK_DIS): the display stops asking the PCH for its reference clock. i915 sets it in
// intel_display_power_suspend_late ("Tweaked Wa_14010685332", cnp..adp PCHs) and clears it on resume. Cleared here on
// the way out of state 0, before anything touches the display.
#define XIFB_PW_REFCLK   0x10000u
#define XIFB_SCHICKEN1   0xC2000u
// bit 17 (with 15 and 16): during system sleep the display core goes down as i915 does for s2idle on display 11+
// (intel_display_power_suspend_late: icl_display_core_uninit, then bxt_enable_dc9): DC states and DMC handlers off,
// DBUF slices off, CDCLK PLL off, every display power well request cleared (PWR_WELL_CTL1/2, AUX, DDI: wells to 0),
// DC9. On the way back, before the panel: DC9 off, wells, CDCLK, DBUF and the DMC program as they were. The combo PHY
// is left initialised. All Raptor Lake reports that reached SLP_S0 with S0ixStandby release the wells and use DC9.
// Display 13 has its own sequence (xifb_dc13.h), not tried on hardware yet.
#define XIFB_PW_DC9      0x20000u
// PSR, transcoder A (display 12+ keep the SRD registers per transcoder: i915 _SRD_*_A at 0x60800)
#define XIFB_PSR_STATUS  0x60840                     // bits 31:29 state (0 idle, 2 in self refresh)
#define XIFB_PSR_PERF    0x60844                     // counts while in self refresh
#define XIFB_PSR_DBG     0x60860                     // exit masks
#define XIFB_DC_STATE    0x45504                     // DC_STATE_EN: bits 1:0 = 1 up to DC5, 2 up to DC6
#define XIFB_BLANK_S     120
#define XIFB_PW_KNOWN    (XIFB_PW_WM | XIFB_PW_MEMUP | XIFB_PW_DCPR | XIFB_PW_DMC | XIFB_PW_WELLS | XIFB_PW_DBUF | XIFB_PW_QGV | XIFB_PW_BLANK | 0xf00u | XIFB_PW_PSR | XIFB_PW_DC | XIFB_PW_PANEL | XIFB_PW_REFCLK | XIFB_PW_DC9)
#define XIFB_DBUF_S0     0x45008                     // DBUF_CTL_S(0): bit 31 power request, bit 30 power state
#define XIFB_DBUF_S1     0x44fe8                     // DBUF_CTL_S(1)
#define XIFB_PWR_DRIVER  0x45404                     // HSW_PWR_WELL_CTL2: well i requested at bit 2i+1, on at bit 2i
#define XIFB_FUSE_STATUS 0x42000                     // bit 27-n: power gate n distributed
#define XIFB_CLKREQ      0x101038                    // CLKREQ_POLICY, bit 1: MEM_UP_OVRD
#define XIFB_DCPR2       0x46434                     // CHICKEN_DCPR_2, bits 27:24
#define XIFB_P1_WM0      0x70240
#define XIFB_P1_SAGV     0x70258                         // display 13 and later
#define XIFB_PIPE_STATUS 0x70058                     // bit 31: the pipe ran out of data (sticky, written back to clear)
#define XIFB_PCODE_CTL   0x138124
#define XIFB_PCODE_DATA  0x138128
#define XIFB_PCODE_DATA1 0x13812c
#define XIFB_MTL_LATENCY 0x45780                     // levels 0/1, 2/3 and 4/5, 13 bits each (display 14 and later)
#define XIFB_MTL_SAGV    0x4578c
// one read from the power controller's mailbox (i915 __snb_pcode_rw); false when it is busy, late or refuses
static bool xifbPcodeRead(uint32_t cmd, uint32_t *v)
{
    if (xr(XIFB_PCODE_CTL) & (1u << 31)) return false;
    xw(XIFB_PCODE_DATA, *v); xw(XIFB_PCODE_DATA1, 0); xw(XIFB_PCODE_CTL, (1u << 31) | cmd);
    uint32_t st = 0;
    for (int i = 0; i < 2000; i++) { st = xr(XIFB_PCODE_CTL); if (!(st & (1u << 31))) break; IODelay(10); }
    if (st & 0x800000ffu) return false;
    *v = xr(XIFB_PCODE_DATA); return true;
}

// Vblank. Apple's boot NDRV has no vertical blank interrupt, so IOGraphics never got one and macOS paced the whole
// desktop at its 30 Hz fallback. The GPU's interrupt belongs to XeGfx, which enables pipe A's vblank for us and calls
// back from it ("xgVblank"). IOGraphics turns it on only now and then to resynchronise (vblThrottle, which needs the
// detailed timing below), so this costs next to nothing when idle.
#define XIFB_VBL_SLOTS  4

// Sleep, stage 1 (diagnostic, boot-arg -xefbsleep): IONDRVFramebuffer registers power states that forbid system sleep
// (kIOPMPreventSystemSleep, since a boot driver cannot bring the display back). With the boot-arg the flag is dropped, and
// the registers below are recorded on the way down and again on the way up, before anything is touched, to learn what the
// display engine loses in the platform's sleep state. Names as in i915; offsets that a generation lacks just read as junk.
static const struct { uint32_t off; const char *name; } kXifbSleepRegs[] = {
    {0x42000, "FUSE_STATUS"}, {0x45400, "PWR_WELL_CTL1"}, {0x45404, "PWR_WELL_CTL2"}, {0x45504, "DC_STATE_EN"},
    {0x46000, "CDCLK_CTL"}, {0x46070, "CDCLK_PLL_ENABLE"}, {0x51004, "DSSM"}, {0x45008, "DBUF_CTL_S0"}, {0x44fe8, "DBUF_CTL_S1"},
    {0x46010, "DPLL0_ENABLE"}, {0x46014, "DPLL1_ENABLE"}, {0x164280, "DPCLKA_CFGCR0"}, {0x164284, "DPLL0_CFGCR0"},
    {0x164288, "DPLL0_CFGCR1"}, {0x162100, "PORT_COMP_DW0_A"}, {0x64c00, "PHY_MISC_A"}, {0x64000, "DDI_BUF_CTL_A"},
    {0x64100, "DDI_BUF_CTL_B"}, {0x64010, "AUX_CH_CTL_A"}, {0xc7200, "PP_STATUS"}, {0xc7204, "PP_CONTROL"},
    {0xc7208, "PP_ON_DELAYS"}, {0xc720c, "PP_OFF_DELAYS"}, {0xc8250, "BLC_PWM_CTL"}, {0xc8254, "BLC_PWM_FREQ"},
    {0xc8258, "BLC_PWM_DUTY"}, {0x46140, "TRANS_CLK_SEL_A"}, {0x60400, "TRANS_DDI_FUNC_CTL_A"}, {0x60540, "DP_TP_CTL_A"},
    {0x60544, "DP_TP_STATUS_A"}, {0x60000, "TRANS_HTOTAL_A"}, {0x6000c, "TRANS_VTOTAL_A"}, {0x70008, "TRANS_CONF_A"},
    {0x6001c, "PIPE_SRCSZ_A"}, {0x70180, "PLANE_CTL_1_A"}, {0x70188, "PLANE_STRIDE_1_A"}, {0x7019c, "PLANE_SURF_1_A"},
    {0x7027c, "PLANE_BUF_1_A"}, {0x70080, "CUR_CTL_A"}, {0x44404, "DE_PIPE_IMR_A"}, {0x60800, "PSR_CTL_A"},
    {0xc000, "GUC_STATUS"}, {0xa090, "RC_CONTROL"}, {0x138104, "RC_STATE"},
    // port A's combo PHY (set-up, then what the link's levels need) and the south display's clocks and chicken bits
    {0x162014, "PORT_CL_DW5_A"}, {0x162028, "PORT_CL_DW10_A"}, {0x162104, "PORT_COMP_DW1_A"}, {0x162120, "PORT_COMP_DW8_A"},
    {0x162124, "PORT_COMP_DW9_A"}, {0x162128, "PORT_COMP_DW10_A"}, {0x162804, "PORT_PCS_DW1_A"}, {0x162888, "PORT_TX_DW2_A"},
    {0x162890, "PORT_TX_DW4_A"}, {0x162894, "PORT_TX_DW5_A"}, {0x16289c, "PORT_TX_DW7_A"}, {0x1628a0, "PORT_TX_DW8_A"},
    {0xc6204, "PCH_RAWCLK_FREQ"}, {0x46408, "NDE_RSTWRN_OPT"}, {0xc2000, "SOUTH_CHICKEN1"}, {0xc2020, "SOUTH_DSPCLK_GATE_D"},
};
#define XIFB_SLEEP_N (sizeof kXifbSleepRegs / sizeof kXifbSleepRegs[0])

class XeGfxIntelFramebuffer : public IONDRVFramebuffer {
    OSDeclareDefaultStructors(XeGfxIntelFramebuffer)
    // Native HDMI contribution: no automatic start; consumers arrive in PR3.
    bool fHdmiWant=false,fHdmiProfile=false,fHdmiHeld=false,fHdmiStopping=false;
    bool fHdmiPublished=false,fHdmiMapped=false,fHdmiRegistered=false;
    bool fHdmiPublishing=false,fHdmiPmTransition=false,fHdmiWsTransition=false;
    bool fHdmiPmWakePending=false;
    XeHDMI::Route fHdmiRoute{};XeHDMI::Result fHdmiLastResult=XeHDMI::Busy;
    XeHdmiProfile::State fHdmiState{};
    XeMirror::Session fHdmiPipe;
    // A single explicit publication request runs on a kernel thread call,
    // not in the calling process's sysctl stack. The parent and call remain
    // resident for this boot, as do potentially published scanout pages.
    thread_call_t fHdmiPrepareCall=nullptr;
    uint32_t fHdmiPrepareStep=0,fHdmiPrepareResult=0,fHdmiPrepareGates=0;
    void hdmiPrepareMark(uint32_t step){
        __atomic_store_n(&fHdmiPrepareStep,step,__ATOMIC_RELEASE);
        XIFBLOG("HDMI PR4-R3 prepare step=%u",step);
    }
    uint8_t fHdmiEdid[XeModes::TransportBytes]={};unsigned fHdmiEdidLen=0;
    uint32_t fHdmiOldPlane=0,fHdmiOldCursor=0,fHdmiWm=0;
    IOBufferMemoryDescriptor *fHdmiMemory=nullptr;
    IOService *fHdmiResident=nullptr;
    XeGfxHDMIPortNub *fHdmiNub=nullptr;
    XeGfxIntelHDMIFramebuffer *fHdmiFb=nullptr;
    uint64_t fHdmiOffset=0;
    struct HdmiIo {
        volatile uint32_t *regs;
        uint32_t read(uint32_t r){return regs[r/4];}
        void write(uint32_t r,uint32_t v){regs[r/4]=v;}
        void delay(){IOSleep(1);}
        void pause(){IOSleep(100);}
    };
    bool hdmiClaimed() {
        auto *pci=OSDynamicCast(IOPCIDevice,getProvider());
        return pci&&!pci->isInactive()&&pci->getProperty("nmxgpu-claimed")==kOSBooleanTrue;
    }
    XeHDMI::Route hdmiVbt(IOPCIDevice *pci) {
        // Independent from the primary backlight path. The exact Dell
        // exposes an unaligned OpRegion; read its original address only.
        const uint32_t asls=pci?pci->configRead32(0xfc):0;
        if(!asls||asls>0xffffe000u)return {};
        const uint32_t rs=8192;
        auto *r=static_cast<uint8_t*>(IOMalloc(rs));if(!r)return {};
        XeHDMI::Route route{};bool raw=false;
        if(physCopy(asls,r,rs)&&!memcmp(r,"IntelGraphicsMem",16)){
            const uint32_t major=r[0x17],minor=r[0x16],n=xifbLe(r+0x3c2,4);
            uint64_t pa=uint64_t(xifbLe(r+0x3be,4))<<32|xifbLe(r+0x3ba,4);
            if(major>=2&&(xifbLe(r+0x58,4)&4)&&pa&&n>=64&&n<=(1u<<20)){
                if(major>2||minor>=1)pa=(pa>=rs&&pa<=UINT64_MAX-asls)?pa+asls:0;
                if(pa&&pa<=UINT64_MAX-n)if(auto *v=static_cast<uint8_t*>(IOMalloc(n))){
                    if(physCopy(pa,v,n)){raw=n>=48&&!memcmp(v,"$VBT",4);if(raw)route=XeHDMI::vbtRoute(v,n);}
                    IOFree(v,n);
                }
            }
            if(!raw)route=XeHDMI::vbtRoute(r+0x400,0x1800);
        }
        IOFree(r,rs);return route;
    }
    // Called under fPowerLock. IOKit's getPowerState reports the current
    // acknowledged ordinal, while fPwrState is our requested hardware state.
    void hdmiRefreshPmGateLocked(){
        if(fHdmiPmWakePending&&XeHdmiReview::pmComplete(true,fPwrState,getPowerState())){
            fHdmiPmWakePending=false;fHdmiPmTransition=false;
        }
    }
    bool hdmiHardwareIdle() {
        hdmiRefreshPmGateLocked();
        if(!fHdmiProfile||!fR||fHdmiStopping||fHdmiPmTransition||fHdmiWsTransition||!hdmiClaimed()||fPwrState!=2||
           fPanelOff||fWsAsleep||fBlank||fPower||fMux.away()||
           fHdmiPipe.running||fHdmiPipe.dirty||
           fHdmiState.phase==XeHdmiProfile::Down||fHdmiState.phase==XeHdmiProfile::Blocked)return false;
        const uint32_t a=rd(0x70008),b=rd(0x71008),port=rd(0x64100),well=rd(0x45404);
        const uint32_t bp=rd(0x71180);
        return a!=~0u&&b!=~0u&&port!=~0u&&well!=~0u&&bp!=~0u&&(a&(1u<<31))&&
            !(b&0xc0000000u)&&!(port&(1u<<31))&&!(bp&(1u<<31))&&rd(0x7127c)==0&&(well&3)==3&&
            XeHdmiPower::hardwareSafe(rd(0x45504),rd(XIFB_PSR_CTL),rd(XIFB_PSR2_CTL));
    }
    // Only before any B link is enabled, with fPowerLock. HPD IRQ is
    // deliberately masked in this profile: no upstream handler consumes B.
    XeHDMI::Result hdmiReadLocked(uint8_t *edid,unsigned &len) {
        static_assert(XeModes::TransportBytes==XeHDMI::MaxBytes,"DDC capacity mismatch");
        len=0;if(!hdmiHardwareIdle())return XeHDMI::Busy;
        HdmiIo io{fR};auto irq=XeHdmiHpdIrq::protect(io);
        if(irq.result!=XeHdmiHpdIrq::Protected)return XeHDMI::Busy;
        return XeHDMI::edid(io,fHdmiRoute.pin,edid,len,XeModes::TransportBytes);
    }
    bool hdmiReleaseUnpublished() {
        // Once IOGraphics might have mapped the memory, preserve it until
        // reboot (review point: later PR3 must agree on client retirement).
        if(fHdmiPublished)return false;
        if(fHdmiMapped){
            const OSSymbol *fn=OSSymbol::withCStringNoCopy("xgScanoutUnmap");int err=ENXIO;
            const bool ok=fn&&fHdmiResident&&fHdmiResident->callPlatformFunction(fn,false,
                (void*)(uintptr_t)fHdmiOffset,nullptr,nullptr,&err)==kIOReturnSuccess&&!err;
            if(fn)fn->release();
            if(!ok)return false;
            fHdmiMapped=false;
        }
        if(fHdmiResident){fHdmiResident->release();fHdmiResident=nullptr;}
        if(fHdmiMemory){fHdmiMemory->complete();fHdmiMemory->release();fHdmiMemory=nullptr;}
        fHdmiOffset=0;return true;
    }
    bool hdmiAllocate() {
        if(fHdmiMemory||fHdmiMapped)return false;
        hdmiPrepareMark(20);
        fHdmiMemory=IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
            kIODirectionInOut|kIOMemoryPhysicallyContiguous|kIOMapWriteCombineCache,
            XeSurface::BYTES,0x7ffffff000ull);
        if(!fHdmiMemory)return false;
        hdmiPrepareMark(21);
        if(fHdmiMemory->prepare()!=kIOReturnSuccess){fHdmiMemory->release();fHdmiMemory=nullptr;return false;}
        auto *kva=fHdmiMemory->getBytesNoCopy();
        if(!kva||fHdmiMemory->getLength()<XeSurface::BYTES){hdmiReleaseUnpublished();return false;}
        hdmiPrepareMark(22);
        bzero(kva,XeSurface::BYTES);__asm__ __volatile__("sfence" ::: "memory");
        hdmiPrepareMark(23);
        const unsigned n=XeSurface::BYTES/4096;
        auto *pg=static_cast<uint64_t*>(IOMalloc(size_t(n)*8));
        if(!pg){hdmiReleaseUnpublished();return false;}
        bool ok=true;
        for(unsigned i=0;i<n&&ok;++i){IOByteCount len=0;
            pg[i]=fHdmiMemory->getPhysicalSegment(IOByteCount(i)<<12,&len,kIOMemoryMapperNone);
            ok=pg[i]&&!(pg[i]&0xfffu)&&len>=4096;}
        hdmiPrepareMark(24);
        if(ok)if(auto *m=serviceMatching("XeGfxResident")){fHdmiResident=copyMatchingService(m);m->release();}
        if(fHdmiResident){
            if(auto *stage=fHdmiResident->copyProperty("XeGfxStage")){
                auto *value=OSDynamicCast(OSNumber,stage);
                ok=ok&&value&&value->unsigned64BitValue()==7;
                stage->release();
            }
        }
        const OSSymbol *fn=OSSymbol::withCStringNoCopy("xgScanoutMap");
        struct {unsigned long long off;int err;} out={0,ENXIO};
        hdmiPrepareMark(25);
        const bool mapped=ok&&fn&&fHdmiResident&&!fHdmiResident->isInactive()&&
            fHdmiResident->callPlatformFunction(fn,false,pg,(void*)(uintptr_t)n,(void*)(uintptr_t)0xff,&out)==kIOReturnSuccess&&!out.err;
        hdmiPrepareMark(26);
        if(fn)fn->release();IOFree(pg,size_t(n)*8);
        if(!mapped){hdmiReleaseUnpublished();return false;}
        fHdmiMapped=true;fHdmiOffset=out.off;
        if(!XeSurface::range(out.off,rd(XeSurface::A_LIVE))){
            if(!hdmiReleaseUnpublished())fHdmiState.failure(false);
            return false;
        }
        return true;
    }
    bool hdmiMoveDdb(uint32_t plane,uint32_t cursor) {
        if(!fCurLock)return false;
        IOInterruptState st=IOSimpleLockLockDisableInterrupt(fCurLock);
        wr(XIFB_P1_BUF,plane);wr(XIFB_CUR_BUF,cursor);
        wr(XIFB_P1_SURF,rd(XIFB_P1_SURF));wr(XIFB_CUR_BASE,rd(XIFB_CUR_BASE));
        IOSimpleLockUnlockEnableInterrupt(fCurLock,st);
        return framesRun()&&rd(XIFB_P1_BUF)==plane&&rd(XIFB_CUR_BUF)==cursor;
    }
    bool hdmiLatchPinned() {
        if(!XeSurface::range(fHdmiOffset,rd(XeSurface::A_LIVE))||
           rd(XeSurface::B_LIVE)!=rd(XeSurface::A_LIVE)||
           rd(XeSurface::B_SURF)!=rd(XeSurface::B_LIVE)||
           rd(XeSurface::A_STRIDE)!=0x78||rd(XeSurface::B_STRIDE)!=0x78||
           rd(XeSurface::B_CTL)!=0x84000008u||!(rd(XeSurface::HPD)&XeHDMI::HPDB))return false;
        HdmiIo io{fR};io.write(XeSurface::B_SURF,uint32_t(fHdmiOffset));return XeSurface::waitLive(io,uint32_t(fHdmiOffset));
    }
    bool hdmiStopLocked() {
        if(fHdmiFb){fHdmiFb->retireBoot();fHdmiFb->setOnline(false);}
        bool ok=true;
        if(fHdmiPipe.dirty){
            if(!fR||fPanelOff||fPwrState!=2)ok=false;
            else {HdmiIo io{fR};XeMirror::finish(io,fHdmiPipe);ok=!fHdmiPipe.failed&&!fHdmiPipe.dirty;}
        }
        if(ok&&fHdmiHeld){
            ok=fR&&fPwrState==2&&!fPanelOff&&!(rd(0x71180)&(1u<<31))&&
                !(rd(0x71008)&0xc0000000u)&&rd(0x7127c)==0&&
                hdmiMoveDdb(fHdmiOldPlane,fHdmiOldCursor);
            if(ok){fHdmiHeld=false;scanoutHold(false,"");}
        }
        fHdmiState.powerDown(ok);
        if(!ok)XIFBLOG("HDMI: unverified B handback; pinned resources retained, reboot required");
        return ok;
    }
    // A normal initial PM/WSAA transition must not spend our one-shot
    // admission before any child or mapping exists. Block concurrent
    // prepare/activate until the whole transition actually returns.
    void hdmiTransition(bool entering,bool ws){
        if(!fHdmiProfile||!fPowerLock)return;
        IOLockLock(fPowerLock);
        if(ws)fHdmiWsTransition=entering;else {fHdmiPmTransition=entering;fHdmiPmWakePending=false;}
        if(entering&&fHdmiState.transitionNeedsStop(fHdmiMemory!=nullptr,fHdmiPublished))
            (void)hdmiStopLocked();
        IOLockUnlock(fPowerLock);
    }
    void hdmiQuiesce(){
        if(!fHdmiProfile||!fPowerLock)return;
        IOLockLock(fPowerLock);fHdmiStopping=true;(void)hdmiStopLocked();IOLockUnlock(fPowerLock);
    }
    bool hdmiControllerIdentity(IOPCIDevice *pci){
        if(!pci)return false;
        auto *idRaw=getProperty("IOFBDependentID");
        auto *idxRaw=getProperty("IOFBDependentIndex");
        auto *id=OSDynamicCast(OSNumber,idRaw);
        auto *idx=OSDynamicCast(OSNumber,idxRaw);
        const uint64_t real=pci->getRegistryEntryID();
        uint64_t controller=0;
        if(!XeHdmiPresent::primaryIdentity(idRaw!=nullptr,id?id->unsigned64BitValue():0,
              idxRaw!=nullptr,idx!=nullptr,idx?idx->unsigned64BitValue():0,real,controller))return false;
        if(!idRaw&&!setProperty("IOFBDependentID",(unsigned long long)controller,64))return false;
        if(!idxRaw&&!setProperty("IOFBDependentIndex",0ull,32)){
            if(!idRaw)removeProperty("IOFBDependentID");return false;
        }
        note("XeFBHDMIController","source=%s id=%llx pci=%llx index=0",
            idRaw?"existing":"pci-registry",(unsigned long long)controller,(unsigned long long)real);
        return true;
    }
    bool hdmiPublicationAllowed(){
        IOLockLock(fPowerLock);
        const bool ok=!fHdmiStopping&&!fHdmiPmTransition&&!fHdmiWsTransition&&
            fHdmiState.phase==XeHdmiProfile::Preparing;
        IOLockUnlock(fPowerLock);return ok;
    }
    static void hdmiPrepareFire(thread_call_param_t me,thread_call_param_t){
        auto *f=static_cast<XeGfxIntelFramebuffer*>(me);
        IOService *child=nullptr;
        const IOReturn result=f->hdmiPrepareWorker(&child);
        if(child)child->release();
        __atomic_store_n(&f->fHdmiPrepareResult,uint32_t(result),__ATOMIC_RELEASE);
        f->hdmiPrepareMark(result==kIOReturnSuccess?100:101);
    }
    IOReturn hdmiPrepare(IOService **out) {
        if(!out||!fHdmiProfile||!fPowerLock)return kIOReturnUnsupported;
        *out=nullptr;
        // A successful child is retrieved, never published twice. Retry
        // only a completed refusal before allocating or exposing any pages.
        if(__atomic_load_n(&fHdmiPrepareStep,__ATOMIC_ACQUIRE)==100)return hdmiGetPrepared(out);
        IOLockLock(fPowerLock);
        hdmiRefreshPmGateLocked();
        const auto step=__atomic_load_n(&fHdmiPrepareStep,__ATOMIC_ACQUIRE);
        const bool untouched=!fHdmiMemory&&!fHdmiMapped&&!fHdmiPublished&&!fHdmiPublishing&&!fHdmiRegistered;
        if(!XeHdmiReview::retryPrepare(step,fHdmiState.phase==XeHdmiProfile::Idle,
            untouched,fHdmiStopping,fHdmiPmTransition||fHdmiWsTransition)){
            IOLockUnlock(fPowerLock);return kIOReturnNotReady;
        }
        if(!fHdmiPrepareCall){
            fHdmiPrepareCall=thread_call_allocate(&XeGfxIntelFramebuffer::hdmiPrepareFire,this);
            if(!fHdmiPrepareCall){IOLockUnlock(fPowerLock);return kIOReturnNoMemory;}
            retain(); // one boot, never free an in-flight publication call
        }
        __atomic_store_n(&fHdmiPrepareResult,0u,__ATOMIC_RELEASE);
        hdmiPrepareMark(1);
        IOLockUnlock(fPowerLock);
        thread_call_enter(fHdmiPrepareCall);
        return kIOReturnNotReady;
    }
    IOReturn hdmiPrepareWorker(IOService **out) {
        if(!out||!fHdmiProfile||!fPowerLock)return kIOReturnUnsupported;
        *out=nullptr;
        hdmiPrepareMark(10);
        IOLockLock(fPowerLock);
        hdmiRefreshPmGateLocked();
        auto *pci=OSDynamicCast(IOPCIDevice,getProvider());
        auto *dep=OSDynamicCast(OSNumber,getProperty("IOFBDependentID"));
        const uint64_t controller=dep?dep->unsigned64BitValue():0;
        auto *index=OSDynamicCast(OSNumber,getProperty("IOFBDependentIndex"));
        const uint32_t gates=(!pci?1u:0u)|(!controller?2u:0u)|
            (fHdmiState.phase!=XeHdmiProfile::Idle?4u:0u)|(fHdmiStopping?8u:0u)|
            (fHdmiPmTransition?16u:0u)|(fHdmiWsTransition?32u:0u)|
            (!index||index->unsigned64BitValue()!=0?64u:0u);
        __atomic_store_n(&fHdmiPrepareGates,gates,__ATOMIC_RELEASE);
        if(gates){
            XIFBLOG("HDMI PR4-R3 admission gates=%02x",gates);
            IOLockUnlock(fPowerLock);return kIOReturnNotReady;
        }
        hdmiPrepareMark(11);
        fHdmiLastResult=hdmiReadLocked(fHdmiEdid,fHdmiEdidLen);
        if(fHdmiLastResult!=XeHDMI::OK||
           !XeModes::supports(fHdmiEdid,fHdmiEdidLen)||!fHdmiState.begin()){
            IOLockUnlock(fPowerLock);return kIOReturnNotReady;
        }
        hdmiPrepareMark(12);
        if(!hdmiAllocate()){if(fHdmiState.phase==XeHdmiProfile::Preparing)fHdmiState.failure(!fHdmiMapped);
            IOLockUnlock(fPowerLock);return kIOReturnNoMemory;}
        hdmiPrepareMark(30);
        IOByteCount len=0;const IOPhysicalAddress pa=fHdmiMemory->getPhysicalSegment(0,&len,kIOMemoryMapperNone);
        auto *fb=new XeGfxIntelHDMIFramebuffer;auto *nub=new XeGfxHDMIPortNub;
        if(!pa||len<XeSurface::BYTES||(pa&0xfff)||!fb||!nub||!fb->init()||!nub->init()||
           !fb->configure(pa,fHdmiMemory->getBytesNoCopy(),fHdmiEdid,fHdmiEdidLen,controller,true)){
            if(fb)fb->release();if(nub)nub->release();
            const bool released=hdmiReleaseUnpublished();fHdmiState.failure(released);
            IOLockUnlock(fPowerLock);return kIOReturnNoMemory;
        }
        hdmiPrepareMark(31);
        fb->prepareBoot();fb->setModeOwner(this,&XeGfxIntelFramebuffer::hdmiSetMode);
        fHdmiFb=fb;fHdmiNub=nub;
        // Treat the pages as published before attach/start can reach clients.
        // Never hold the hardware lock across IOKit registration.
        fHdmiPublished=true;fHdmiPublishing=true;pci->retain();
        IOLockUnlock(fPowerLock);
        nub->setName("XeGfxHDMI");
        hdmiPrepareMark(40);
        const bool nubAttached=hdmiPublicationAllowed()&&nub->attach(pci);
        hdmiPrepareMark(41);
        const bool attached=nubAttached&&hdmiPublicationAllowed()&&nub->start(pci);
        hdmiPrepareMark(42);
        if(attached)for(unsigned i=0;i<200&&nub->getPowerState()!=1&&hdmiPublicationAllowed();++i)IOSleep(10);
        hdmiPrepareMark(43);
        const bool fbAttached=attached&&nub->getPowerState()==1&&hdmiPublicationAllowed()&&fb->attach(nub);
        hdmiPrepareMark(44);
        const bool started=fbAttached&&hdmiPublicationAllowed()&&fb->start(nub);
        hdmiPrepareMark(45);
        IOLockLock(fPowerLock);
        const bool ready=started&&!fHdmiStopping&&!fHdmiPmTransition&&!fHdmiWsTransition&&fHdmiState.prepared();
        if(!ready)fHdmiState.failure(true);
        IOLockUnlock(fPowerLock);
        // Registration can run family callbacks; never hold fPowerLock here.
        hdmiPrepareMark(50);
        if(ready)fb->registerService();
        hdmiPrepareMark(51);
        IOLockLock(fPowerLock);
        const bool published=ready&&!fHdmiStopping&&!fHdmiPmTransition&&!fHdmiWsTransition&&
            !fb->isInactive()&&fHdmiState.phase==XeHdmiProfile::Prepared;
        if(published){fHdmiRegistered=true;fHdmiPublishing=false;fb->retain();*out=fb;}
        if(!published){
            if(fHdmiState.phase==XeHdmiProfile::Prepared||fHdmiState.phase==XeHdmiProfile::Preparing)
                fHdmiState.failure(true);
            fHdmiFb=nullptr;fHdmiNub=nullptr;fHdmiRegistered=false;
        }
        IOLockUnlock(fPowerLock);
        if(!published){
            hdmiPrepareMark(60);
            // terminate requires a successfully started IOFramebuffer;
            // attach without start is undone by detach. No MMIO lock
            // across any IOKit lifetime callback. Keep backing pages pinned.
            const auto fbAction=XeHdmiReview::retire(fbAttached,started,fb->isInactive());
            if(fbAction==XeHdmiReview::Terminate)fb->terminate(0);
            else if(fbAction==XeHdmiReview::Detach)fb->detach(nub);
            const auto nubAction=XeHdmiReview::retire(nubAttached,attached,nub->isInactive());
            if(nubAction==XeHdmiReview::Terminate)nub->terminate();
            else if(nubAction==XeHdmiReview::Detach)nub->detach(pci);
            fb->release();nub->release();
            IOLockLock(fPowerLock);fHdmiPublishing=false;IOLockUnlock(fPowerLock);
        }
        pci->release();
        return published?kIOReturnSuccess:kIOReturnNotReady;
    }
    IOReturn hdmiGetPrepared(IOService **out) {
        if(!out||!fHdmiProfile||!fPowerLock)return kIOReturnUnsupported;
        *out=nullptr;
        IOLockLock(fPowerLock);
        const bool ok=fHdmiRegistered&&!fHdmiStopping&&fHdmiFb&&!fHdmiFb->isInactive()&&
            (fHdmiState.phase==XeHdmiProfile::Prepared||fHdmiState.phase==XeHdmiProfile::Active);
        if(ok){fHdmiFb->retain();*out=fHdmiFb;}
        IOLockUnlock(fPowerLock);
        return ok?kIOReturnSuccess:kIOReturnNotReady;
    }
    IOReturn hdmiActivate(IOService *who) {
        if(!fHdmiProfile||!fPowerLock)return kIOReturnUnsupported;
        IOLockLock(fPowerLock);
        IOReturn result=kIOReturnNotReady;
        do{
            if(fHdmiState.phase!=XeHdmiProfile::Prepared||!fHdmiRegistered||who!=fHdmiFb||!fHdmiFb||!fHdmiNub||
               fHdmiFb->getPowerState()!=1||fHdmiNub->getPowerState()!=1||
               !hdmiHardwareIdle()||!fHdmiMapped||!fHdmiMemory||!fGopMap||
               fGopMap->getLength()<XeSurface::BYTES||fBasePi.activeWidth!=1920||
               fBasePi.activeHeight!=1080||fBasePi.bytesPerRow!=7680||fBasePi.bitsPerPixel!=32||
               fFlipped||fFlipHold||fBig||fMode||!fCurReady||!fCurDdb||!fCurLock||!fWmLevels||!fLat[0]||fSagvUs>100)break;
            auto *idx=OSDynamicCast(OSNumber,fHdmiFb->getProperty("IOAccelIndex"));
            if(!idx||idx->unsigned32BitValue()!=1||!fHdmiFb->getProperty("IOAccelTypes")||
               !fHdmiFb->clients()||!fHdmiFb->connRegs())break;
            uint8_t fresh[XeModes::TransportBytes]={};unsigned n=0;
            if(hdmiReadLocked(fresh,n)!=XeHDMI::OK||!fHdmiFb->sameEdid(fresh,n))break;
            const unsigned mode=fHdmiFb->nativeMode();
            if(!XeModes::supportsMode(fresh,n,mode))break;
            const auto &tim=XeTiming::get(mode);
            const XifbWm w=xifbWmLevel(tim.h,tim.ht,tim.khz,fLat[0]+fSagvUs+2,31);
            if(!w.need||w.need>992)break;
            auto *lk=flipLock();if(!lk)break;
            IOLockLock(lk);
            const XeBootGop::Snapshot snap={rd(XIFB_P1_STRIDE),rd(XIFB_P1_SURF),rd(0x701ac),
                rd(XIFB_P1_CTL),rd(XIFB_P1_SIZE),rd(XIFB_P1_OFFSET)};
            if(XeBootGop::accept(true,!fFlipped&&!fFlipHold&&!fXTile&&!fMode,
                    true,!fGopStride&&!fGopSurf&&!fArmedSurf,snap)) {
                fGopStride=snap.stride;fGopSurf=snap.surface;
            }
            const bool geometry=!fFlipped&&!fFlipHold&&!fXTile&&snap.stride==0x78&&fGopStride==0x78&&
                snap.surface==snap.live&&snap.surface==fGopSurf&&snap.control==0x84000008u&&snap.size==0x0437077fu&&snap.offset==0;
            IOLockUnlock(lk);if(!geometry)break;
            bool only=true;for(unsigned i=1;i<7;++i)if(rd(0x70180+0x100*i)&(1u<<31))only=false;
            if(!only)break;
            fHdmiOldPlane=rd(XIFB_P1_BUF);fHdmiOldCursor=rd(XIFB_CUR_BUF);
            uint32_t p=0,c=0;
            if(!XeMirror::ddbPlan(fHdmiOldPlane,fHdmiOldCursor,p,c))break;
            HdmiIo underrunIo{fR};
            if(!XeHdmiReview::clearUnderrun(underrunIo,XIFB_PIPE_STATUS))break;
            scanoutHold(true,"HDMI");
            if(!fFlipHold||fFlipped||rd(0x701ac)!=fGopSurf){scanoutHold(false,"");break;}
            fHdmiHeld=true;fHdmiWm=xifbWmReg(w);
            HdmiIo io{fR};
            if(!hdmiMoveDdb(p,c)||(rd(XIFB_PIPE_STATUS)&(1u<<31))){hdmiStopLocked();break;}
            const bool native=XeModes::hdmiSink(fresh,n),qs=native&&XeModes::rgbQuantRangeSelectable(fresh,n);
            if(XeMirror::begin(io,fHdmiPipe,fGopSurf,fGopStride,fHdmiWm,native,false,mode,qs).status!=XeMirror::OK||
               !hdmiLatchPinned()||XeMirror::health(io,fHdmiPipe,uint32_t(fHdmiOffset))!=XeMirror::OK||!fHdmiState.activate()){
                hdmiStopLocked();break;
            }
            fHdmiFb->setOnline(true);result=kIOReturnSuccess;
        }while(false);
        IOLockUnlock(fPowerLock);return result;
    }
    static IOReturn hdmiSetMode(IOService *owner,XeGfxIntelHDMIFramebuffer *fb,unsigned mode) {
        auto *f=OSDynamicCast(XeGfxIntelFramebuffer,owner);
        if(!f||!f->fPowerLock)return kIOReturnUnsupported;
        IOLockLock(f->fPowerLock);
        IOReturn rc=kIOReturnNotReady;
        if(f->fHdmiState.phase==XeHdmiProfile::Active&&fb==f->fHdmiFb&&fb->modeAllowed(mode)&&
           f->fHdmiPipe.running&&!f->fHdmiStopping&&!f->fPower&&f->fPwrState==2&&!f->fPanelOff&&!f->fWsAsleep){
            const auto &t=XeTiming::get(mode);const XifbWm w=xifbWmLevel(t.h,t.ht,t.khz,f->fLat[0]+f->fSagvUs+2,31);
            if(w.need&&w.need<=992){
                HdmiIo io{f->fR};const auto wm=xifbWmReg(w);
                fb->setChanging(true);
                const auto r=XeModeSwitch::run(io,f->fHdmiPipe,uint32_t(f->fHdmiOffset),fb->nativeMode(),mode,f->fHdmiWm,wm,
                    [&](){return f->hdmiLatchPinned();},[&](unsigned id){return fb->commitMode(id);});
                fb->setChanging(false);
                if(r==XeModeSwitch::Applied){f->fHdmiWm=wm;rc=kIOReturnSuccess;}
                else if(r==XeModeSwitch::Failed){f->hdmiStopLocked();rc=kIOReturnIOError;}
                else if(r==XeModeSwitch::Restored)rc=kIOReturnIOError;
            }
        }
        IOLockUnlock(f->fPowerLock);return rc;
    }
    uint8_t fEdid[256]; int fEdidLen = 0; uint32_t fHz16 = 0, fMmW = 0, fMmH = 0;
    IOMemoryMap *fMmio = nullptr; volatile uint32_t *fR = nullptr;
    IOBufferMemoryDescriptor *fCurMem = nullptr; IOMemoryMap *fCurMap = nullptr; uint32_t *fCurKva = nullptr;
    uint64_t fCurPte[XIFB_CUR_BYTES / 4096] = {};
    IOSimpleLock *fCurLock = nullptr; bool fCurReady = false, fCurDdb = false, fCurOn = false;
    bool fCurWanted = false; uint32_t fCurWhy = 1;   // pages and lock are there; the PLANE_SURF last logged while waiting
    uint16_t fDevice = 0; uint32_t fDdbStart = 0, fDdbLast = 0;
    // what differs between display engines, as i915 does it. Meteor/Arrow Lake (0x7dxx) put a PAT index in GGTT
    // PTEs (mtl_ggtt_pte_encode; everything older sets only "present", gen8_ggtt_pte_encode)
    bool isMtl() const { return (fDevice & 0xff00) == 0x7d00; }
    // Tiger Lake, Rocket Lake and Alder/Raptor Lake-S are display 12, with no SAGV watermark registers
    // (HAS_HW_SAGV_WM is display 13 and later): there 0x70158 is cursor watermark level 6
    bool isDisplay12() const {
        const uint16_t d = fDevice & 0xfff0;
        return (fDevice & 0xff00) == 0x9a00 || (fDevice & 0xff00) == 0x4c00 || d == 0x4680 || d == 0x4690 || d == 0xa780;
    }
    // Alder Lake-P/H/N and Raptor Lake-P/H/U
    bool isDisplay13() const { const uint16_t f = fDevice & 0xff00; return (f == 0x4600 || f == 0xa700) && !isDisplay12(); }
    uint32_t rd(uint32_t o) { return fR[o / 4]; }
    void wr(uint32_t o, uint32_t v) { fR[o / 4] = v; }
    void waitFrame() { uint32_t a = rd(0x70040); for (int i = 0; i < 50 && rd(0x70040) == a; i++) IODelay(500); }
    // our PTEs, rewritten when anything else changed them; PAT index 2 (uncached) like i915 gives scanout on MTL
    void curPtes() {
        volatile uint64_t *g = (volatile uint64_t *)((volatile uint8_t *)fR + XIFB_GSM) + (XIFB_CUR_GGTT >> 12);
        bool chg = false;
        for (unsigned i = 0; i < sizeof fCurPte / sizeof fCurPte[0]; i++) if (g[i] != fCurPte[i]) { g[i] = fCurPte[i]; chg = true; }
        if (chg) { wr(0x101008, 1); (void)rd(0x101008); }
    }
    // Two steps (upstream PR #25). IOFramebuffer asks for the hardware cursor once, in open(). Where the firmware's
    // framebuffer still covers our 128 pages at start (it is moved away seconds later), one check at start left a software
    // cursor for the whole boot. So the capability is claimed once the pages exist, and images are declined, which
    // IOFramebuffer then draws itself, until the plane is as needed.
    bool curAlloc() {
        int off = 0;
        if (PE_parse_boot_argn("-xeintelfbnohwc", &off, sizeof off) || !fR) return false;
        const size_t bytes = XIFB_CUR_BYTES;
        fCurMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut, bytes, 0x7ffffff000ull);
        if (!fCurMem || fCurMem->prepare() != kIOReturnSuccess) { XIFBLOG("hw cursor off: no memory"); return false; }
        fCurMap = fCurMem->createMappingInTask(kernel_task, 0, kIOMapAnywhere | kIOMapWriteCombineCache);
        if (!fCurMap) { XIFBLOG("hw cursor off: no mapping"); return false; }
        fCurKva = (uint32_t *)fCurMap->getVirtualAddress();
        for (unsigned i = 0; i < sizeof fCurPte / sizeof fCurPte[0]; i++) {
            IOByteCount len = 0; addr64_t pa = fCurMem->getPhysicalSegment((IOByteCount)i * 4096, &len, kIOMemoryMapperNone);
            if (!pa || (pa & 0xfff)) { XIFBLOG("hw cursor off: page %u at %llx", i, (unsigned long long)pa); return false; }
            fCurPte[i] = pa | 1 | (isMtl() ? (1ull << 53) : 0);
        }
        bzero(fCurKva, bytes); curFlush(fCurKva, bytes);
        fCurLock = IOSimpleLockAlloc();
        return fCurLock != nullptr;
    }
    bool curArm() {
        if (fCurReady) return true;
        if (!fCurWanted) return false;
        // Accept the GOP's framebuffer wherever the firmware put it, as long as it ends below our cursor pages. The block
        // is PLANE_SURF (page aligned base) for PLANE_STRIDE (64 byte units, linear) times PLANE_SIZE height (field is
        // height - 1, bits 31:16) bytes, the same arithmetic as fbr_target_scanned() in xg_fbreloc.h. A tiled plane has
        // another stride unit, so it is refused rather than guessed at. The idea of not pinning the address comes from a
        // public fork's 0.9.5 (a laptop whose GOP sits at 0xff600000); this check is our own.
        // plane 1's DBUF allocation is whatever the firmware gave it, read as i915 does (skl_ddb_entry_init_from_hw:
        // start in bits 11:0, last block in bits 27:16). All 2048 blocks on the Legion, 1024-2047 here (Raptor Lake-S).
        // curDdb() carves the cursor's 32 blocks from its end. A GOP framebuffer at GGTT 0 is also valid.
        const uint32_t surf = rd(XIFB_P1_SURF), pctl = rd(XIFB_P1_CTL);
        const uint64_t fbBytes = ((uint64_t)(rd(XIFB_P1_STRIDE) & 0x7ffu) * (fXTile ? 512u : 64u)) * (((rd(XIFB_P1_SIZE) >> 16) & 0xffffu) + 1u);
        const uint64_t fbEnd = (uint64_t)surf + ((fbBytes + 0xfffu) & ~0xfffull);
        const bool tiled = oddTile(pctl);                                  // PLANE_CTL_TILED bits 12:10, 0 is linear
        const bool overlap = !fbBytes || fbEnd > XIFB_CUR_GGTT;      // the block must end at or below our 128 pages (also refuses one above)
        const uint32_t ddb = rd(XIFB_P1_BUF);
        fDdbStart = ddb & 0xfffu; fDdbLast = (ddb >> 16) & 0xfffu;
        if (rd(XIFB_CUR_CTL) || (surf & 0xfffu) || tiled || overlap || fDdbLast < fDdbStart + 255u) {
            if (surf != fCurWhy) {                                       // one line per address, not one per image
                fCurWhy = surf;
                XIFBLOG("hw cursor waiting: display not as needed (cur %08x surf %08x end %llx buf %08x ctl %08x)", rd(XIFB_CUR_CTL),
                        surf, (unsigned long long)fbEnd, ddb, pctl);
            }
            return false;
        }
        XIFBLOG("hw cursor ready: %ux%u ARGB at GGTT %08x, firmware framebuffer %08x-%llx, DBUF %u-%u", XIFB_CUR_DIM,
                XIFB_CUR_DIM, XIFB_CUR_GGTT, surf, (unsigned long long)fbEnd, fDdbStart, fDdbLast);
        __atomic_store_n(&fCurReady, true, __ATOMIC_RELEASE);
        return true;
    }
    // The cursor's watermark for the time the memory stops to change speed, which display 13 and later has apart from the levels
    // (i915 tgl_compute_sagv_wm). Six lines are enough up to about 100 Hz; on a faster screen the pipe ran out of data when the cursor
    // moved (issue 50). Never less than the firmware gives plane 1 for the same time.
    XifbWm curSagv() {
        XifbWm w = { 6, 16, 32 };
        const XifbWm c = fTimingOk && fWmLevels && fSagvUs ? xifbWmLevel(XIFB_CUR_DIM, fT[NVK5_T_HTOT], fT[NVK5_T_PCLK] / 1000, fLat[0] + fSagvUs, 255)
                                                           : XifbWm{ 0, 0, 0 };
        const uint32_t fw = rd(XIFB_P1_SAGV), fwLines = fw >> 31 ? (fw >> 14) & 0x1fffu : 0, lines = fwLines <= 255 && fwLines > c.lines ? fwLines : c.lines;
        if (lines > w.lines) { w.lines = lines; w.blocks = lines * (XIFB_CUR_DIM * 4 / 512 + 1) + 1; w.need = w.blocks + (w.blocks + 9) / 10 + 1; }
        return w;
    }
    // its share, before it is taken from plane 1; what is left must still hold the firmware's own watermarks for the plane
    void curShare() {
        if (isDisplay12() || fCurDdb || fDdbLast < fDdbStart) return;
        const uint32_t size = fDdbLast + 1u - fDdbStart, a = rd(XIFB_P1_WM0) & 0xfffu, b = rd(XIFB_P1_SAGV) & 0xfffu, plane = a > b ? a : b, need = curSagv().need;
        if (need > fCurBlocks && plane + (plane + 9) / 10 + 1 + need <= size) fCurBlocks = need;
    }
    // the cursor takes the last blocks of plane 1's allocation: 32, i915's single-pipe cursor share, or what its highest
    // watermark level needs
    void curDdb() {
        if (fCurDdb) return;
        curShare();
        wr(XIFB_P1_BUF, ((fDdbLast - fCurBlocks) << 16) | fDdbStart); wr(XIFB_P1_SURF, rd(XIFB_P1_SURF)); waitFrame(); waitFrame();
        wr(XIFB_CUR_BUF, (fDdbLast << 16) | (fDdbLast - fCurBlocks + 1u));
        // where the memory may change speed at level 0, level 0 covers that time too (i915 tgl_compute_sagv_wm)
        const XifbWm w0 = isDisplay12() && fTimingOk && fWmLevels ? xifbWmLevel(XIFB_CUR_DIM, fT[NVK5_T_HTOT], fT[NVK5_T_PCLK] / 1000,
                                                                              fLat[0] + fSagvUs, 31) : XifbWm{ 0, 0, 0 };
        wr(XIFB_CUR_WM0, w0.need && w0.need <= fCurBlocks && w0.lines > 3 ? xifbWmReg(w0) : (1u << 31) | (3u << 14) | 8u);
        if (!isDisplay12()) {
            const XifbWm s = curSagv();
            wr(XIFB_CUR_SAGV, s.need <= fCurBlocks ? xifbWmReg(s) : (1u << 31) | (6u << 14) | 16u);
            XIFBLOG("hw cursor: %u blocks, watermark for the memory's change of speed %08x (plane 1: %08x)", fCurBlocks, rd(XIFB_CUR_SAGV), rd(XIFB_P1_SAGV));
        }
        fCurDdb = true;
    }
    void curRegs(SInt32 x, SInt32 y, bool on) {
        if (fBlank) on = false;
        uint32_t pos = (x < 0 ? (1u << 15) | (uint32_t)(-x & 0xfff) : (uint32_t)(x & 0xfff)) |
                       (y < 0 ? (1u << 31) | ((uint32_t)(-y & 0xfff) << 16) : ((uint32_t)(y & 0xfff) << 16));
        wr(XIFB_CUR_POS, pos);
        wr(XIFB_CUR_CTL, on ? (1u << 14) | 0x23u : 0);  // trickle feed off, ARGB 256x256
        wr(XIFB_CUR_BASE, XIFB_CUR_GGTT + fCurSlot * XIFB_CUR_SLOT);   // arms CTL, POS, WM and BUF_CFG
    }
    // The registers change at a vblank, the memory at once, so an image is never written where the display reads: the two
    // halves take turns, and curFree() waits for the vblank that leaves the one to be written. Every image is 256x256:
    // with 128x128 slots as well, a cursor changing size (shake to locate) could show a grid of old small images.
    unsigned fCurSlot = 0; uint32_t fCurFrame = 0;                      // the half in the registers; the frame it was armed or hidden in
    void curFree(unsigned slot) {
        const uint32_t base = XIFB_CUR_GGTT + slot * XIFB_CUR_SLOT;
        for (int i = 0; i < 25 && fCurImg && !fBlank; i++) {
            // hidden: the address no longer tells, one new frame does
            if (fCurVis ? (rd(XIFB_CUR_LIVE) & ~0xfffu) != base : rd(0x70040) != fCurFrame) return;
            IOSleep(1);
        }
    }
    // The display reads memory around the CPU's cache, so what was written must leave it before the address is armed
    // (i915: drm_clflush_virt_range before scanout). A write-combined mapping does not guarantee it: the same pages also
    // have the allocation's own cached mapping.
    static void curFlush(const void *p, size_t n) {
        __asm__ __volatile__("mfence" ::: "memory");
        for (uintptr_t a = (uintptr_t)p, e = a + n; a < e; a += 64) __asm__ __volatile__("clflush (%0)" :: "r"(a) : "memory");
        __asm__ __volatile__("mfence" ::: "memory");
    }
    SInt32 fCurX = 0, fCurY = 0; bool fCurVis = false, fCurImg = false;
    uint32_t fBlCtl = XIFB_BL_CTL, fBlPeriod = 0, fBlMin = 0;                          // 0: no backlight control, the display stays an external one
    XifbAuxBl fBlAux;                                // the panel takes its level over the AUX channel; the PWM is then not touched
    struct BlAux { bool rd(uint32_t a, uint8_t *v) { return xifbDpcd(a, v, false); } bool wr(uint32_t a, const uint8_t *b, int n) { return xifbDpcdPut(a, b, n); } void ms(unsigned n) { IOSleep(n); } };
    uint32_t blNow() { return fBlAux.kind ? fBlAux.level : rd(fBlCtl + 8); }
    void auxFlags(uint32_t v) { fBlAux.old = v & 2; fBlAux.noSdp = v & 4; }
    // with fPowerLock held, the panel powered and the DC states off
    bool blAuxOn(uint32_t duty) {
        BlAux a; const uint32_t n = fBlAux.again; const bool ok = fBlAux.on(a, duty);
        if (!ok || fBlAux.again != n)
            XIFBLOG("backlight: the panel %s over AUX (level %u, says %u, 344 %02x to %02x, %u more tries, hello %u ms, %u failed)",
                    ok ? "took its settings late" : "did not take its settings", duty, fBlAux.got, fBlAux.was, fBlAux.now, fBlAux.again - n, fBlAux.helloMs, fBlAux.errs);
        return ok;
    }
    void blSet(uint32_t duty) {
        if (!fBlAux.kind) { wr(fBlCtl + 8, duty); return; }
        if (fPowerLock) IOLockLock(fPowerLock);
        // no power or no light: what comes back up starts with this level
        if (fPanelOff) fPnl.blduty = duty;
        if (fPanelOff || fBlDark) { if (duty) fBlSaved[2] = duty; }
        else {
            if (fPower & XIFB_PW_DC) dcSet(0);
            const uint32_t late = fBlAux.late;
            BlAux a; if (!fBlAux.set(a, duty) && fBlAux.errs <= 8) XIFBLOG("backlight: level %u refused over AUX (%u of %u)", duty, fBlAux.errs, fBlAux.sets);
            if (fBlAux.late != late) XIFBLOG("backlight: the panel had stopped listening to AUX, turned on again (level %u, says %u, 344 %02x to %02x)", duty, fBlAux.got, fBlAux.was, fBlAux.now);
            if (fPower & XIFB_PW_DC) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
        }
        if (fPowerLock) IOLockUnlock(fPowerLock);
    }
    uint32_t fT[NVK5_TIMING_WORDS] = {};             // the panel's detailed timing from its EDID
    bool fTimingOk = false;
    uint32_t fClock = 0;                             // the pixel clock it really runs at (xifb_vblclock.h)
    uint32_t frameClock() const { return gVblClock && fClock ? fClock : fT[NVK5_T_PCLK]; }
    struct Vbl { IOFBInterruptProc proc; OSObject *target; void *ref; volatile bool on; };
    Vbl fVbl[XIFB_VBL_SLOTS] = {};
    IOService *fXe = nullptr;
    const OSSymbol *fXeVblank = nullptr;
    IOLock *fVblLock = nullptr;          // slot changes and the on/off write they lead to, as one step
    // the slot an interrupt reference from registerForInterruptType points at, or null for the superclass's own
    Vbl *vblSlot(void *ref) {
        for (auto &v : fVbl) if (ref == &v) return &v;
        return nullptr;
    }
    static void vblIrq(void *me_) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_;
        // XeGfx calls from its interrupt work loop; read the pointer once, a client may be unregistering
        const bool rest = me->fVblRest.take();
        for (auto &v : me->fVbl) {
            IOFBInterruptProc proc = __atomic_load_n(&v.proc, __ATOMIC_ACQUIRE);
            // after a rest IOGraphics (whose target is this framebuffer) is told although it has turned it off; nobody else is
            if (proc && (v.on || (rest && v.target == me))) proc(v.target, v.ref);
        }
        if (rest) gVblRestGiven++;
    }
    // --- the vblank's time after self refresh (xifb_vblrest.h) ---
    XifbVblRest fVblRest;
public:
    static int gVblRest, gVblRestTimes, gVblRestGiven, gVblClock, gVblClockHz;
private:
    uint64_t frameAbs() const {                  // one frame of the mode on the panel now
        uint64_t abs = 0;
        const uint32_t vt = fSizes ? fRate[fMode & 15].vtot : fT[NVK5_T_VTOT];
        if (const uint32_t hz = frameClock()) nanoseconds_to_absolutetime((uint64_t)fT[NVK5_T_HTOT] * vt * 1000000000ull / hz, &abs);
        return abs;
    }
    void vblRestFlip() {                         // a frame was handed over; thread context, no lock held
        const uint32_t n = gVblRest > 0 && fTimingOk && fXe && fVblLock && (fPower & XIFB_PW_PSR) ? (uint32_t)gVblRest : 0;
        if (!fVblRest.flip(mach_absolute_time(), n ? frameAbs() : 0, fPsrCtlSet & 0xfu, n)) return;
        gVblRestTimes++;
        IOLockLock(fVblLock); vblUpdate(); IOLockUnlock(fVblLock);
    }
    // XeGfx keeps pages ready for new windows by the size of the desktop: told when it is up and after a change
    void deskSay() {
        const OSSymbol *fn = fXe ? OSSymbol::withCStringNoCopy("xgDesktop") : nullptr;
        if (!fn) return;
        const uint32_t s = __atomic_load_n(&fMode, __ATOMIC_ACQUIRE) >> 4;
        const uint32_t w = fSizes ? fSize[s].w : fBasePi.activeWidth, h = fSizes ? fSize[s].h : fBasePi.activeHeight;
        if (w && h) fXe->callPlatformFunction(fn, false, (void *)(uintptr_t)w, (void *)(uintptr_t)h, nullptr, nullptr);
        fn->release();
    }
    // the interrupt runs while any client wants it; false until XeGfx is up. Called with fVblLock held.
    bool vblUpdate() {
        bool on = fVblRest.wanted();
        for (auto &v : fVbl) on |= v.proc && v.on;
        if (!fXe)
            if (OSDictionary *m = serviceMatching("XeGfxResident")) { fXe = copyMatchingService(m); m->release(); deskSay(); }
        if (!fXeVblank) fXeVblank = OSSymbol::withCStringNoCopy("xgVblank");
        return fXe && fXeVblank && fXe->callPlatformFunction(fXeVblank, false, (void *)&XeGfxIntelFramebuffer::vblIrq, this,
                                                             (void *)(uintptr_t)on, nullptr) == kIOReturnSuccess;
    }
    // --- screen power (see XIFB_PW_WM) ---
    uint32_t fCurBlocks = 32, fLat[XIFB_WM_LEVELS] = {}, fSagvUs = 0, fWmP[XIFB_WM_LEVELS] = {}, fWmC[XIFB_WM_LEVELS] = {}, fWmFw[XIFB_WM_LEVELS] = {};
    unsigned fWmLevels = 0, fWmTop = 0;          // levels this display has; the highest usable one, 0 for none
    uint32_t fPower = 0, fFwClkreq = 0, fFwDcpr2 = 0;
    IOLock *fPowerLock = nullptr;
    static XeGfxIntelFramebuffer *gFb;
    // Only early in start(): later the mailbox belongs to i915 in XeGfx, which starts after this framebuffer
    void wmLatency() {
        const unsigned n = isDisplay12() ? 8 : 6;
        if (isMtl()) {
            for (unsigned i = 0; i < n; i++) fLat[i] = (rd(XIFB_MTL_LATENCY + (i & ~1u) * 2) >> (i & 1 ? 16 : 0)) & 0x1fffu;
            fSagvUs = rd(XIFB_MTL_SAGV) & 0x1fffu;
        } else {
            uint32_t lo = 0, hi = 1, us = 0;
            if (!xifbPcodeRead(0x6, &lo) || !xifbPcodeRead(0x6, &hi)) { XIFBLOG("power: no memory latencies from the power controller"); return; }
            for (unsigned i = 0; i < n; i++) fLat[i] = ((i < 4 ? lo : hi) >> (8 * (i & 3))) & 0xffu;
            if (xifbPcodeRead(0x23, &us)) fSagvUs = us & 0xffffu;
        }
        xifbWmLatency(fLat, n, isMtl() ? 6 : 3);
        fWmLevels = n;
    }
    // after curArm() and before the cursor's first image, so that curDdb() gives the cursor its share
    void wmSetup() {
        const uint32_t ctl = rd(XIFB_P1_CTL), max = isDisplay12() ? 31 : 255, size = (fDdbLast & 0xfffu) + 1u - fDdbStart;
        const uint32_t w = (rd(XIFB_P1_SIZE) & 0x1fffu) + 1u;
        for (unsigned i = 0; i < XIFB_WM_LEVELS; i++) fWmFw[i] = rd(XIFB_P1_WM0 + 4 * i);
        // the plain layout only: our cursor, a linear plane 1 that is on, and no second plane to leave behind
        if (!fWmLevels || !fCurReady || !fTimingOk || !(ctl & (1u << 31)) || oddTile(ctl) || (rd(XIFB_P1_CTL + 0x100) & (1u << 31)) ||
            !(fWmFw[0] & (1u << 31))) return;
        const uint32_t khz = fT[NVK5_T_PCLK] / 1000, ht = fT[NVK5_T_HTOT];
        curShare();
        uint32_t cur = fCurBlocks;
        for (unsigned i = 1; i < fWmLevels; i++) {
            const XifbWm p = xifbWmLevel(w, ht, khz, fLat[i], max), c = xifbWmLevel(XIFB_CUR_DIM, ht, khz, fLat[i], max);
            const uint32_t share = c.need > cur ? c.need : cur;
            if (!p.need || !c.need || p.need + share > size) break;
            cur = share; fWmTop = i; fWmP[i] = xifbWmReg(p); fWmC[i] = xifbWmReg(c);
        }
        fCurBlocks = cur;
    }
    // Both planes take the new levels at the next vblank. Level 0 stays the firmware's: it already allows for the memory
    // changing speed. The last two registers of display 13 and later are not levels, so only fWmLevels are written
    IOReturn powerSet(uint32_t v) {
        if ((v & ~XIFB_PW_KNOWN) || !fPowerLock) return kIOReturnBadArgument;
        if(fHdmiProfile){
            IOLockLock(fPowerLock);
            const auto d=XeHdmiPower::decide(true,fHdmiPipe.dirty,fPower,v);
            IOLockUnlock(fPowerLock);
            return d==XeHdmiPower::Noop?kIOReturnSuccess:kIOReturnBusy;
        }
        if (((v & XIFB_PW_WM) && !fWmTop) || ((v & XIFB_PW_MEMUP) && !isDisplay12()) || ((v & XIFB_PW_DCPR) && isMtl())) return kIOReturnUnsupported;
        if ((v & XIFB_PW_DMC) && !(fPower & XIFB_PW_DMC) && !xifbDmcFw(fDevice)) return kIOReturnUnsupported;
        if ((v & XIFB_PW_WELLS) && (!isDisplay12() || fDsc)) return kIOReturnUnsupported;
        if ((v & XIFB_PW_DBUF) && !(fPower & XIFB_PW_DBUF) && !dbufMovable()) return kIOReturnUnsupported;
        if ((v & XIFB_PW_QGV) && (!isDisplay12() || isMtl())) return kIOReturnUnsupported;
        if ((v & XIFB_PW_BLANK) && !(fPower & XIFB_PW_BLANK) && (!fCurReady || !fBlankCall)) return kIOReturnUnsupported;
        if ((v & XIFB_PW_PSR) && !psrCapable()) return kIOReturnUnsupported;
        if ((v & XIFB_PW_PANEL) && !(fPower & XIFB_PW_PANEL) && !panelCapable()) return kIOReturnUnsupported;
        if ((v & XIFB_PW_REFCLK) && !(v & XIFB_PW_PANEL)) return kIOReturnBadArgument;
        if ((v & XIFB_PW_DC9) && (!(v & XIFB_PW_REFCLK) || !(isDisplay12() || isDisplay13()) || isMtl())) return kIOReturnBadArgument;
        if (fPanelOff || fMux.away()) return kIOReturnNotReady;      // nothing changes while the panel is down or not ours
        // the DMC enters DC5/DC6 only with the other pipes' wells off and the eDP pipe idle in self refresh (i915:
        // assert_can_enable_dc5/dc6); without its firmware nothing restores the display on the way out
        if ((v & XIFB_PW_DC) && (!(v & XIFB_PW_PSR) || !(v & XIFB_PW_DMC) || !(v & XIFB_PW_WELLS))) return kIOReturnBadArgument;
        IOLockLock(fPowerLock);
        IOReturn res = kIOReturnSuccess;
        // DC states off before anything else changes (i915 holds the DC_off well around display programming)
        if (fPower & XIFB_PW_DC) { dcSet(0); fPower &= ~XIFB_PW_DC; }
        if ((fPower & XIFB_PW_PSR) && !(v & XIFB_PW_PSR)) { psrDisable(); fPower &= ~XIFB_PW_PSR; }
        if ((v ^ fPower) & XIFB_PW_BLANK) blank(v & XIFB_PW_BLANK);
        if ((v ^ fPower) & XIFB_PW_QGV) {
            if (!qgvSet(v & XIFB_PW_QGV)) { IOLockUnlock(fPowerLock); return kIOReturnIOError; }
        }
        if ((v ^ fPower) & XIFB_PW_DBUF) {
            if (!dbufMove(v & XIFB_PW_DBUF)) { IOLockUnlock(fPowerLock); return kIOReturnIOError; }
        }
        if ((v ^ fPower) & XIFB_PW_WELLS) {
            if (v & XIFB_PW_WELLS) { if (!wellsOff()) { IOLockUnlock(fPowerLock); return kIOReturnBusy; } }
            else wellsRestore();
        }
        if ((v ^ fPower) & XIFB_PW_DMC) {
            if (v & XIFB_PW_DMC) { fDmcResult = dmcLoad(); if (fDmcResult) { IOLockUnlock(fPowerLock); return kIOReturnError; } }
            else dmcHandlersOff();
        }
        // only the bits concerned, and back to what the firmware had in them
        if ((v ^ fPower) & XIFB_PW_MEMUP) wr(XIFB_CLKREQ, (rd(XIFB_CLKREQ) & ~2u) | (v & XIFB_PW_MEMUP ? 0 : fFwClkreq & 2u));
        if ((v ^ fPower) & XIFB_PW_DCPR) wr(XIFB_DCPR2, (rd(XIFB_DCPR2) & ~0x0f000000u) | (v & XIFB_PW_DCPR ? 0x0f000000u : fFwDcpr2 & 0x0f000000u));
        if (fWmTop) wmWrite(v);
        if ((v & XIFB_PW_PSR) && !(fPower & XIFB_PW_PSR) && !psrEnable()) { v &= ~(XIFB_PW_PSR | XIFB_PW_DC); res = kIOReturnIOError; }
        if ((v & XIFB_PW_DC) && (rd(XIFB_DC_STATE) & 0xbu) == 0) lostSave();   // the last moment when no read can meet DC5/DC6
        if ((v & XIFB_PW_DC) && !fPsrLate) { if (!dcSet(v & XIFB_PW_DC6 ? 2 : 1)) { dcSet(0); v &= ~XIFB_PW_DC; res = kIOReturnIOError; } }
        fPower = v;
        IOLockUnlock(fPowerLock);
        powerNote();
        return res;
    }
    // ---- PSR1 (i915 intel_psr.c: intel_psr_enable_sink, intel_psr_enable_source, hsw_activate_psr1, intel_psr_exit) ----
    // display 12 and 13 (Tiger Lake to Raptor Lake), where the SRD registers sit in transcoder A and AUX A is at 0x64010
    bool psrCapable() const {
        return !isMtl() && (isDisplay12() || (fDevice & 0xff00) == 0x4600 || (fDevice & 0xff00) == 0xa700);
    }
    bool fPsrLate = false;                                           // allowed, but only after macOS's first frames: xifbMuxSettle()
    uint8_t fPsrSinkSt = 0, fPsrSinkErr = 0;                         // what the panel last said about it
    uint8_t fPsrVer = 0, fPsrCaps = 0, fPsrSync = 0; bool fPsrTps3 = false; int fPsrErr = -1; uint32_t fPsrDbgFw = 0, fPsrCtlSet = 0;
    // transcoder A must be running DisplayPort SST (TRANS_DDI_FUNC_CTL mode 2) to a sink that reports PSR
    bool psrProbe() {
        const uint32_t f = rd(0x60400);
        if (!(f & (1u << 31)) || ((f >> 24) & 7) != 2 || fExt.port) { fPsrErr = 1; return false; }   // a monitor has no use for it
        uint8_t v = 0, c = 0, d = 0, l = 0;
        if (!xifbDpcd(0x070, &v, false) || !xifbDpcd(0x071, &c, false) || !xifbDpcd(0x002, &d, false)) { fPsrErr = 2; return false; }
        if (!xifbDpcd(0x2009, &l, false)) l = 0;                   // DP_SYNCHRONIZATION_LATENCY_IN_SINK
        fPsrVer = v; fPsrCaps = c; fPsrTps3 = d & 0x40; fPsrSync = l & 0xf;
        if (!v) { fPsrErr = 3; return false; }
        return true;
    }
    bool psrEnable() {
        fPsrLate = false;                                            // asked for by hand
        if (!psrProbe()) return false;
        if (rd(XIFB_PSR_CTL) & (1u << 31)) psrDisable();             // the firmware's own, if it left one
        uint8_t b = 1; xifbDpcd(0x600, &b, true);                    // DP_SET_POWER: D0
        // DP_PSR_EN_CFG: CRC verification, main link off in self refresh (no link standby), then the enable bit
        b = 0x04; if (!xifbDpcd(0x170, &b, true)) { fPsrErr = 4; return false; }
        b |= 0x01; if (!xifbDpcd(0x170, &b, true)) { fPsrErr = 4; return false; }
        // exits on memory-up, hotplug, LPSP and the sleep timer masked, as i915 does below display 20
        fPsrDbgFw = rd(XIFB_PSR_DBG); wr(XIFB_PSR_DBG, (1u << 28) | (1u << 27) | (1u << 26) | (1u << 25));
        uint32_t idle = 6; if (fPsrSync + 1u > idle) idle = fPsrSync + 1u; if (idle > 15) idle = 15;
        // enable, max sleep 0x1f, CRC, TP1 and TP2/TP3 2500 us (i915's safest times), TP3 when the sink has it
        fPsrCtlSet = (1u << 31) | (0x1fu << 20) | (1u << 10) | (2u << 8) | (2u << 4) | idle | (fPsrTps3 ? 1u << 11 : 0);
        wr(XIFB_PSR_CTL, (rd(XIFB_PSR_CTL) & (1u << 29)) | fPsrCtlSet);
        fPsrErr = 0;
        XIFBLOG("power: PSR%u on (sink caps %02x, sync latency %u, idle frames %u, TP%c)", fPsrVer > 1 ? 1 : fPsrVer, fPsrCaps, fPsrSync,
                idle, fPsrTps3 ? '3' : '2');
        return true;
    }
    // what fPower asks for: self refresh, then the DC states
    void psrAllow() {
        fPsrLate = false;
        if ((fPower & XIFB_PW_PSR) && !psrEnable()) fPower &= ~(XIFB_PW_PSR | XIFB_PW_DC);
        if (fPower & XIFB_PW_DC) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
    }
    // with fPowerLock held, the DC states off around the AUX channel
    bool psrStuck() {
        if (fPower & XIFB_PW_DC) dcSet(0);
        bool answered = true, err = false; int alone = 0;
        for (int i = 0; i < 4 && answered && !err; i++) {
            if (i) IOSleep(25);
            const uint32_t before = rd(XIFB_PSR_STATUS); uint8_t st = 0, e = 0;
            answered = xifbDpcd(0x2008, &st, false) && xifbDpcd(0x2006, &e, false);   // DP_PSR_STATUS, DP_PSR_ERROR_STATUS
            if (!answered) break;
            fPsrSinkSt = st; fPsrSinkErr = e; err = xifbMuxSinkError(st, e);
            if (e & 7) xifbDpcd(0x2006, &e, true);                   // cleared by writing it back
            if (!xifbMuxSinkAlone(st, before, rd(XIFB_PSR_STATUS))) { if (!err) break; } else alone++;
        }
        if (fPower & XIFB_PW_DC) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
        const bool stuck = answered && (err || alone == 4);
        if (stuck) XIFBLOG("mux: the panel is stuck in self refresh (state %u, errors %02x)", fPsrSinkSt & 7, fPsrSinkErr);
        return stuck;
    }
    void psrDisable() {
        wr(XIFB_PSR_CTL, rd(XIFB_PSR_CTL) & ~(1u << 31));
        for (int i = 0; i < 2000 && (rd(XIFB_PSR_STATUS) >> 29); i++) IOSleep(1);   // back to idle (i915 waits 2 s)
        uint8_t z = 0; xifbDpcd(0x170, &z, true);
        if (fPsrDbgFw || fPsrCtlSet) wr(XIFB_PSR_DBG, fPsrDbgFw);
    }
    // ---- DC5/DC6 (i915 gen9_set_dc_state / gen9_write_dc_state: the DMC may hold the old value, so rewrite until it sticks) ----
    bool dcSet(uint32_t st) {
        const uint32_t v = (rd(XIFB_DC_STATE) & ~3u) | st;
        wr(XIFB_DC_STATE, v);
        int rewrites = 0, rereads = 0;
        do {
            if (rd(XIFB_DC_STATE) != v) { wr(XIFB_DC_STATE, v); rewrites++; rereads = 0; }
            else if (rereads++ > 5) break;
        } while (rewrites < 100);
        if (rewrites >= 100) XIFBLOG("power: DC_STATE_EN %08x did not stick (%08x)", v, rd(XIFB_DC_STATE));
        return rewrites < 100;
    }
    // ---- panel, port, transcoder and PLL off/on (XIFB_PW_PANEL), eDP on combo PHY port A, display 12 and 13 ----
    // Down: hsw_crtc_disable + intel_ddi_post_disable_dp + intel_pps_off + icl_ddi_combo_disable_clock + icl_pll_disable.
    // Up: icl_pll_enable + intel_pps_on + tgl_ddi_pre_enable_dp (clock, transcoder function, sink D0, link training) +
    // hsw_crtc_enable. Everything the firmware set is saved on the way down and written back. The link is trained again
    // with the lane levels the firmware's training left in the sink (DPCD 0x103-0x106): the combo PHY keeps its swing
    // tables, so there is no vswing programming here; if the sink wants other levels the training fails and says so.
    struct XifbPanel { uint32_t pp, ddi, tp, func, conf, clk, pll, cfg0, cfg1, dpclka, p1, blctl, blduty, surf; unsigned dpll; XifbScaler sc; XifbPipe12 p12; uint32_t other[14]; };
    XifbPanel fPnl = {}; uint8_t fPnlDpcd[11] = {};
    // transcoder A, pipe A, plane 1A and cursor A registers that DC5/DC6 does not keep for a disabled pipe (seen
    // 18/12: LINK_N1 0x60044 came back 0 after a sleep in DC6 with the panel off, picture split in four); written back
    // before the transcoder is enabled, as intel_set_transcoder_timings / intel_cpu_transcoder_set_m1_n1 / skl planes do
    static constexpr uint32_t kPnlRegs[] = {
        0x60000, 0x60004, 0x60008, 0x6000c, 0x60010, 0x60014, 0x60028, 0x6001c,       // timings, vsync shift, pipe source
        0x60030, 0x60034, 0x60040, 0x60044, 0x60038, 0x6003c, 0x60048, 0x6004c,       // data/link M/N 1 and 2
        0x60410, 0x70030,                                                             // MSA misc, PIPEMISC
        0x70188, 0x7018c, 0x70190, 0x701a4, 0x701cc, 0x701c0, 0x7027c,                // plane 1: stride, pos, size, offset, color, aux, DBUF
        0x70240, 0x70244, 0x70248, 0x7024c, 0x70250, 0x70254, 0x70258, 0x7025c, 0x70268,  // plane 1 watermarks
        0x7017c, 0x70140, 0x70144, 0x70148, 0x7014c, 0x70150, 0x70154, 0x70158, 0x7015c, 0x70168,  // cursor DBUF, watermarks
        0x70084, 0x70088,                                                             // cursor base, position
    };
    uint32_t fPnlRegv[sizeof(kPnlRegs) / sizeof(kPnlRegs[0])] = {}; uint32_t fPanelRegFix = 0;
    // the rest of what xifb_dc13.h gives back on display 13; elsewhere only named in the log when a sleep took one
    static constexpr uint32_t kPnlOther[14] = { 0x420c0, 0x46520, 0x4654c, 0x45270, 0x60404, 0x6007c, 0x60420, 0x60424, 0x60428, 0x7002c, 0x70028, 0x70038, 0x7003c, 0x4a480 }; uint32_t fOtherLogs = 0;
    bool fPanelOff = false, fPanelSink = false; int fPanelErr = -1; uint64_t fPanelOffAt = 0; uint32_t fPanelAuxMs = 0, fPanelDownMs = 0, fPanelUpMs = 0, fPanelCr = 0, fPanelEq = 0, fPanelCount = 0;
    // --- panel on a display mux (xifb_mux.h) ---
    XifbMux fMux; XifbMuxSink fMuxSink = {}; bool fMuxOn = false; unsigned fMuxFixed = 0;
    struct MuxAux { bool get(uint32_t a, uint8_t *v) { return xifbDpcd(a, v, false); } void put(uint32_t a, uint8_t v) { xifbDpcd(a, &v, true); } };
    uint8_t fPanelSt[3] = {}, fPanelAdj[2] = {}, fPnlRev = 0; thread_call_t fPanelCall = nullptr; uint32_t fPanelTestS = 0;
    static uint32_t msSince(uint64_t t0) { uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns); return (uint32_t)(ns / 1000000); }
    bool waitReg(uint32_t off, uint32_t mask, uint32_t want, uint32_t ms) {
        for (uint32_t i = 0; i <= ms * 10; i++) { if ((rd(off) & mask) == want) return true; IODelay(100); }
        return false;
    }
    // The firmware sends the panel a compressed picture (DSC). Without power the panel forgets that it is one and the pipe loses its
    // tables, and nothing here sets either up again: such a panel stays on. In start(), with the firmware's wells still on (display 12
    // has pipe A's compression in power well 2, 13 in the pipe's own)
    bool fDsc = false;
    bool dscOn() { return !isMtl() && (rd(0x45404) & (isDisplay12() ? 1u << 2 : 1u << 10)) && (rd(0x78004) & (1u << 31 | 1u << 15)); }
    bool panelCapable() {
        const uint32_t f = rd(0x60400), dpclka = rd(0x164280);
        return !fDsc && psrCapable() && fBlPeriod && (f & (1u << 31)) && ((f >> 24) & 7) == 2 && ((f >> 27) & 0xf) == 1 &&
               (rd(0x64000) & (1u << 31)) && (rd(0xc7200) & (1u << 31)) && (dpclka & 3) <= 1 && !(dpclka & (1u << 10));
    }
    static uint32_t pllEn(unsigned i) { return 0x46010 + 4 * i; }
    static uint32_t pllCfg0(unsigned i) { return i ? 0x16428c : 0x164284; }
    static uint32_t pllCfg1(unsigned i) { return i ? 0x164290 : 0x164288; }
    // the link as the firmware set it up in the panel; only while no other GPU can have changed it
    XifbPnlBl fPnlBl = {}; uint32_t fPnlBlN = 0;
    void linkRead() {
        static const uint16_t dp[11] = { 0x100, 0x101, 0x107, 0x108, 0x115, 0x103, 0x104, 0x105, 0x106, 0x002, 0x00e };
        for (unsigned i = 0; i < 11; i++) { fPnlDpcd[i] = 0; xifbDpcd(dp[i], &fPnlDpcd[i], false); }
        fPnlRev = 0; xifbDpcd(0x000, &fPnlRev, false);
    }
    void panelRead() {
        linkRead();
        if (!fSinkKept.held && fPanelErr <= 0) { WhyIo io = { this }; xifbSinkKeep(io, fSinkKept); }   // xifb_again.h: once, as the firmware left it
        if (fMuxOn) { MuxAux a; xifbMuxSinkRead(a, fMuxSink); }
        if (!fPanelCount && !fPnlBl.valid) {
            MuxAux a; xifbPnlBlSave(a, fPnlBl); uint8_t c[2] = {}; a.get(0x701, &c[0]); a.get(0x702, &c[1]);
            XIFBLOG("panel: brightness settings from the firmware: 721 %02x, level %02x%02x, enable %02x, 724 %02x, 728 %02x (caps %02x %02x)",
                    fPnlBl.v[2], fPnlBl.v[3], fPnlBl.v[4], fPnlBl.v[5], fPnlBl.v[0], fPnlBl.v[1], c[0], c[1]);
        }
    }
    // xifb_lost.h: what a sleep with the power cut takes from the panel's side, given back only where it differs. gRestore is
    // debug.xefb_restore: 1 power sequencer and PWM period, 2 the port's PHY, 4 the cursor, 8 display 12's bus credits and line time, 16 only says what else changed
    XifbPhy fPhyKept = {}; XifbPwrSeq fSeqKept = {}; uint32_t fLostSeq = 0, fLostPhy = 0, fLostSeqN = 0, fLostPhyN = 0, fLostCurN = 0;
    struct LostIo { XeGfxIntelFramebuffer *f; uint32_t rd(uint32_t r) { return f->rd(r); } void wr(uint32_t r, uint32_t v) { f->wr(r, v); } };
    uint32_t pwmReg() { return fBlPeriod && !fBlAux.kind ? fBlCtl : 0; }
    void lostSave() {
        LostIo io = { this };
        xifbSeqSave(io, fSeqKept, pwmReg());
        if (!isMtl()) xifbPhySave(io, fPhyKept);                     // display 14 has other PHYs
    }
    void lostSeq(uint32_t m) { if (m) { fLostSeq |= m; fLostSeqN++; } }
    void lostPhy(uint32_t m) { if (m) { fLostPhy |= m; fLostPhyN++; } }
    // the cursor as the driver last had it (i915 i9xx_cursor_update_arm: control, position, base)
    bool lostCursor() {
        if (!fCurLock || !fCurDdb) return false;
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        const bool lost = fCurVis && fCurImg && !fBlank && !(rd(XIFB_CUR_CTL) & 0x27u);
        if (lost) { curPtes(); curRegs(fCurX, fCurY, true); }
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        if (lost) fLostCurN++;
        return lost;
    }
    // xifb_why.h: kept with the picture on, said when the link does not come back
    XifbWhy fWhy = {}; static XifbWhy gWhyNow; XifbSinkKept fSinkKept = {};
    struct WhyIo {
        XeGfxIntelFramebuffer *f; uint32_t rd(uint32_t r) { return f->rd(r); } bool dpcd(uint32_t a, uint8_t *v) { return xifbDpcd(a, v, false); }
        void wr(uint32_t r, uint32_t v) { f->wr(r, v); } bool dpcdGet(uint32_t a, uint8_t *b, int n) { return xifbDpcdGet(a, b, n); } bool dpcdPut(uint32_t a, const uint8_t *b, int n) { return xifbDpcdPut(a, b, n); }
        void line(const char *s) { XIFBLOG("panel: %s", s); }
        int put(char *b, size_t n, const char *fmt, ...) __attribute__((format(printf, 4, 5))) {
            va_list ap; va_start(ap, fmt); const int w = vsnprintf(b, n, fmt, ap); va_end(ap); return w < 0 ? 0 : (size_t)w < n ? w : n ? (int)n - 1 : 0;
        }
    };
    // before the port leaves the training pattern: afterwards the panel's status is another one
    void panelWhy() {
        WhyIo io = { this }; uint8_t a[3] = {}, b[3] = {};
        for (unsigned i = 0; i < 3; i++) xifbDpcd(0x202 + i, &a[i], false);
        xifbWhyRead(io, gWhyNow, !isMtl()); xifbWhySay(io, fWhy, gWhyNow); xifbWhyCaps(io); xifbSinkGive(io, fSinkKept, false);
        IOSleep(20); for (unsigned i = 0; i < 3; i++) xifbDpcd(0x202 + i, &b[i], false);
        XIFBLOG("panel: why: lanes %02x %02x align %02x, 20 ms later %02x %02x align %02x", a[0], a[1], a[2], b[0], b[1], b[2]);
    }
    // with fPowerLock held
    bool panelDown() {
        if (fPanelOff) return true;
        if (!panelCapable()) { fPanelErr = 1; return false; }
        const uint64_t t0 = mach_absolute_time();
        const bool awake = !(fPower & XIFB_PW_DC) || dcSet(0);
        if (fPower & XIFB_PW_PSR) psrDisable();
        if (!fMux.foreign) panelRead();
        fLostSeq = fLostPhy = 0; if (awake) lostSave();              // not from what DC5/DC6 may answer
        if (awake && !fMux.foreign && fPanelErr <= 0) { WhyIo io = { this }; xifbWhyRead(io, fWhy, !isMtl()); }   // not from a link that did not train
        XifbPanel &s = fPnl;
        s.dpclka = rd(0x164280); s.dpll = s.dpclka & 3;
        for (unsigned i = 0; i < sizeof(kPnlRegs) / sizeof(kPnlRegs[0]); i++) fPnlRegv[i] = rd(kPnlRegs[i]);
        { LostIo io = { this }; xifbScalerSave(io, s.sc); s.p12 = {}; if (isDisplay12()) xifbPipe12Save(io, s.p12); } s.surf = rd(XIFB_P1_SURF);
        for (unsigned i = 0; i < 14; i++) s.other[i] = rd(kPnlOther[i]);
        s.pp = rd(0xc7204); s.ddi = rd(0x64000); s.tp = rd(0x60540); s.func = rd(0x60400); s.conf = rd(XIFB_TRANSCONF);
        s.clk = rd(0x46140); s.pll = rd(pllEn(s.dpll)); s.cfg0 = rd(pllCfg0(s.dpll)); s.cfg1 = rd(pllCfg1(s.dpll));
        s.p1 = fBlank ? fBlankCtl : rd(XIFB_P1_CTL); s.blctl = rd(fBlCtl); s.blduty = fBlDark ? fBlSaved[2] : blNow();
        // backlight: PWM to 0 and off, then the panel's backlight enable; the backlight-off delay (T9)
        if (fBlAux.kind) { BlAux a; fBlAux.set(a, 0); } else { wr(fBlCtl + 8, 0); wr(fBlCtl, s.blctl & ~(1u << 31)); }
        wr(0xc7204, rd(0xc7204) & ~4u); IOSleep(200);
        // plane 1, then the transcoder (state bit 30 clears within a frame)
        wr(XIFB_P1_CTL, s.p1 & ~(1u << 31)); wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));
        wr(XIFB_TRANSCONF, s.conf & ~(1u << 31));
        if (!waitReg(XIFB_TRANSCONF, 1u << 30, 0, 100)) XIFBLOG("panel: transcoder did not stop (%08x)", rd(XIFB_TRANSCONF));
        if (fMux.reach()) { uint8_t d3 = 2; xifbDpcd(0x600, &d3, true); }   // sink to D3 (intel_dp_set_power)
        // transcoder function: enable off, then the port select (intel_ddi_disable_transcoder_func, display 12+)
        wr(0x60400, s.func & ~(1u << 31)); wr(0x60400, s.func & ~((1u << 31) | (0xfu << 27)));
        portOff();
        wr(0x46140, 0);                                              // transcoder clock off
        ppsOff();
        // port clock off, then the PLL: enable off and unlocked, power off
        wr(0x164280, rd(0x164280) | (1u << 10));
        wr(pllEn(s.dpll), rd(pllEn(s.dpll)) & ~(1u << 31)); waitReg(pllEn(s.dpll), 1u << 30, 0, 5);
        wr(pllEn(s.dpll), rd(pllEn(s.dpll)) & ~(1u << 27)); waitReg(pllEn(s.dpll), 1u << 26, 0, 5);
        fPanelOff = true; fPanelErr = 0; fPanelCount++; fPanelDownMs = msSince(t0); fPanelOffAt = mach_absolute_time();
        // with every pipe off the DMC can take the display to DC5/DC6 (i915 keeps DC6 allowed with the display off);
        // without it the halt stayed in PC8 (18/12, sleep with the panel off and DC0)
        if (fPower & XIFB_PW_DC) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
        XIFBLOG("panel: off in %u ms (pp %08x ddi %08x func %08x pll%u %08x, dpcd bw %02x lanes %02x rate %02x set %02x %02x %02x %02x "
                "spread %02x coding %02x max lanes %02x wait %02x)",
                fPanelDownMs, s.pp, s.ddi, s.func, s.dpll, s.pll, fPnlDpcd[0], fPnlDpcd[1], fPnlDpcd[4], fPnlDpcd[5], fPnlDpcd[6],
                fPnlDpcd[7], fPnlDpcd[8], fPnlDpcd[2], fPnlDpcd[3], fPnlDpcd[9], fPnlDpcd[10]);
        return true;
    }
    bool lanesOk(unsigned lanes, uint8_t need) {
        uint8_t st[2] = {};
        if (!xifbDpcd(0x202, &st[0], false) || !xifbDpcd(0x203, &st[1], false)) return false;
        fPanelSt[0] = st[0]; fPanelSt[1] = st[1];
        for (unsigned l = 0; l < lanes; l++) if ((((st[l >> 1] >> (4 * (l & 1))) & 0xf) & need) != need) return false;
        return true;
    }
    // intel_dp_link_train_phy without level changes: TPS1 until every lane has clock recovery, then TPS2 or TPS3 until
    // every lane has channel equalisation and symbol lock, and the lanes are aligned
    bool linkTrain() {
        const unsigned lanes = fPnlDpcd[1] & 0x1f;
        if (!lanes || lanes > 4) { fPanelErr = 10; return false; }
        // the pattern and the lanes' levels go in one message, each time, as i915 does (intel_dp_set_link_train)
        uint8_t msg[5];
        for (unsigned l = 0; l < 4; l++) msg[1 + l] = fPnlDpcd[5 + l] & 0x3f;
        const uint32_t tp = (fPnl.tp & ~(7u << 8)) | (1u << 31);
        msg[0] = 0x21; xifbDpcdPut(0x102, msg, 1 + (int)lanes);
        fPanelCr = 0;
        const uint32_t crUs = (fPnlDpcd[10] & 0x7f) && fPnlRev < 0x14 ? (fPnlDpcd[10] & 0x7f) * 4000u : 100u;
        for (;;) {
            if (crUs >= 1000) IOSleep(crUs / 1000); else IODelay(crUs);
            if (lanesOk(lanes, 1)) break;
            if (++fPanelCr >= 10) { fPanelErr = 11; return false; }
            // what the sink asks for (DPCD 0x206/0x207), recorded; the PHY keeps the firmware's levels
            uint8_t adj[2] = {}; xifbDpcd(0x206, &adj[0], false); xifbDpcd(0x207, &adj[1], false);
            fPanelAdj[0] = adj[0]; fPanelAdj[1] = adj[1];
        }
        // TPS4 only in the second try (linkAnew); it is the one that is sent scrambled, the others say so to the panel
        const unsigned tps = fTps4 ? 4 : fPnlDpcd[9] & 0x40 ? 3 : 2;
        wr(0x60540, tp | ((tps == 4 ? 5u : tps == 3 ? 4u : 1u) << 8));
        msg[0] = tps == 4 ? 7 : (uint8_t)(tps | 0x20); xifbDpcdPut(0x102, msg, 1 + (int)lanes);
        const uint32_t us = (fPnlDpcd[10] & 0x7f) ? (fPnlDpcd[10] & 0x7f) * 4000u : 400u;
        for (fPanelEq = 0; fPanelEq < 6; fPanelEq++) {
            if (us >= 1000) IOSleep(us / 1000); else IODelay(us);
            uint8_t al = 0;
            if (lanesOk(lanes, 7) && xifbDpcd(0x204, &al, false) && (al & 1)) { fPanelSt[2] = al; return true; }
            fPanelSt[2] = al;
            if (!lanesOk(lanes, 1)) { fPanelErr = 12; return false; }
        }
        fPanelErr = 13; return false;
    }
    uint32_t fPanelAgain = 0;                                        // links that needed the second try
    bool fTps4 = false;
    // rate and lanes in one message, as i915 (intel_dp_link_training_set_bw)
    void linkBw() { const uint8_t two[2] = { fPnlDpcd[0], fPnlDpcd[1] }; xifbDpcdPut(0x100, two, 2); }
    // an entry of the panel's own table of rates (eDP 1.4). It counts only while 0x100 is 0, or if written after it (eDP 1.5)
    void linkEntry(uint8_t entry) {
        uint8_t old = 0; xifbDpcd(0x100, &old, false);
        const uint8_t two[2] = { 0, fPnlDpcd[1] }; if (old) xifbDpcdPut(0x100, two, 2); else xifbDpcdPut(0x101, two + 1, 1);
        xifbDpcd(0x115, &entry, true);
    }
    // First the link as the firmware had it, with the picture on
    void linkAsBefore() {
        fTps4 = false;
        if (fPnlDpcd[4] || !fPnlDpcd[0]) {
            // a mux chip in the cable learns the rates from this read, and forgets them without power (i915 WaEdpLinkRateDataReload)
            uint8_t rates[16]; xifbDpcdGet(0x010, rates, 16);
            linkEntry(fPnlDpcd[4]); return;
        }
        // The firmware named the rate in 0x100, and the panel came back from no power on another entry of its table (issue 60: 3, and
        // 0 with the picture on). Before 0x100, so that 0x100 is the last word
        uint8_t now = 0;
        if (xifbDpcd(0x115, &now, false) && now != fPnlDpcd[4]) { XIFBLOG("panel: it came back on entry %02x of its rates, was %02x: given back", now, fPnlDpcd[4]); xifbDpcd(0x115, &fPnlDpcd[4], true); }
        linkBw();
    }
    // Then, if that does not train, the same link as i915 sets it up from nothing: the rate by the panel's table where it has one
    // (intel_edp_set_sink_rates), and TPS4 where both know it (intel_dp_training_pattern; every display from 10 on does)
    void linkAnew() {
        uint8_t rev = 0, spread = 0, edp = 0, t[16] = {}; int entry = -1;
        xifbDpcd(0x000, &rev, false); xifbDpcd(0x003, &spread, false); xifbDpcd(0x700, &edp, false);
        fTps4 = rev >= 0x14 && (spread & 0x80);
        // read also where the entry is only given back: a mux chip in the cable learns the rates from it (linkAsBefore)
        const bool own = fPnlDpcd[4] || !fPnlDpcd[0];
        if ((edp >= 3 || own) && xifbDpcdGet(0x010, t, 16)) entry = xifbRateEntry(t, fPnlDpcd[0], fPnlDpcd[4]);
        if (entry >= 0) linkEntry((uint8_t)entry); else if (own) linkEntry(fPnlDpcd[4]); else linkBw();
        XIFBLOG("panel: set up as Linux would: rev %02x, eDP %02x, rate %s %02x, %s", rev, edp, entry >= 0 || own ? "entry" : "code", entry >= 0 ? entry : own ? fPnlDpcd[4] : fPnlDpcd[0], fTps4 ? "TPS4" : "no TPS4");
    }
    // panel power on (intel_pps_on): the hardware keeps the power-cycle delay; wait for "on, idle, no cycle delay"
    void sinkOn() {
        wr(0xc7204, (rd(0xc7204) & ~4u) | 1u | 2u);
        if (!waitReg(0xc7200, (1u << 31) | (3u << 28) | (1u << 27), 1u << 31, 5000)) fPanelErr = 4;
        // the panel's own power-up time before AUX works (eDP T3, up to 200 ms): the sequencer's delays come from the
        // firmware and can be near zero (PP_ON_DELAYS 00010001 on the G15), so wait here, then until the sink answers. A mux
        // that points elsewhere never answers: no longer than needed there
        IOSleep(200);
        uint8_t rev = 0; uint32_t auxWait = 0; const uint32_t most = fMux.foreign ? 300 : 800;
        while (!(fPanelSink = xifbDpcd(0x000, &rev, false)) && auxWait < most) { IOSleep(10); auxWait += 10; }
        fPanelAuxMs = 200 + auxWait;
    }
    // sink to D0, the link settings the firmware chose, the port on, training. The port's clock and the transcoder's set-up are there
    // how: 0 as the firmware had it, 1 as i915 starts a link from nothing, 2 as the firmware had it with all the panel was told then (xifb_again.h)
    bool sinkTrain(unsigned how) {
        const XifbPanel &s = fPnl;
        uint8_t b = 1; xifbDpcd(0x600, &b, true); IOSleep(1);
        if (fMux.foreign && fPanelSink) { MuxAux a; fMuxFixed = xifbMuxSinkWrite(a, fMuxSink); }
        const uint8_t code[2] = { fPnlDpcd[2], 1 }; xifbDpcdPut(0x107, code, 2);   // spread, and 8b/10b coding: always 1, as i915 does, since a sink may read back 0 there
        WhyIo io = { this }; const bool lanes = how && !fExt.port && !isMtl();   // port A's combo PHY
        if (how == 1 && !fExt.port && xifbSourceName(io)) XIFBLOG("panel: it did not know who drives it: told");
        if (how == 2) { const unsigned n = xifbSinkGive(io, fSinkKept, true); XIFBLOG("panel: %u of its own settings given back", n); }
        if (how == 1) linkAnew(); else linkAsBefore();
        if (lanes) xifbLanesAgain(io, fWhy);                         // i915 does this twice as well: before the port is on, and with the first pattern
        // TPS1 on the port, then the port buffer (intel_ddi_prepare_link_retrain)
        wr(0x60540, (s.tp & ~(7u << 8)) | (1u << 31));
        wr(fDdi, s.ddi | (1u << 31)); IODelay(600);
        if (!waitReg(fDdi, 1u << 7, 0, 10)) XIFBLOG("panel: port buffer still idle (%08x)", rd(fDdi));
        if (lanes) xifbLanesAgain(io, fWhy);
        return linkTrain();
    }
    // --- a monitor on DisplayPort (xifb_ext.h); boot-arg xeintelfbext=0: the port is not looked at, as before ---
    XifbExt fExt; uint32_t fDdi = 0x64000, fExtLogs = 0; uint8_t fExtDsc = 0; thread_call_t fExtCall = nullptr;
    // in start(), before the EDID is read. The AUX channel follows the port the firmware chose
    void extFind() {
        int on = 1; PE_parse_boot_argn("xeintelfbext", &on, sizeof on);
        const unsigned port = psrCapable() ? xifbDpPort(rd(0x60400)) : 0;
        if (!on || port < 2) return;
        // the channel's power well. The Type-C ones need more than a request (i915 icl_tc_phy_aux_power_well_enable): only as the firmware left them
        const unsigned at = 2 * (port - 1);
        if (!(rd(0x45444) >> at & 1) && port < 4) { wr(0x45444, rd(0x45444) | 2u << at); waitReg(0x45444, 1u << at, 1u << at, 10); }
        if (!(rd(0x45444) >> at & 1)) { XIFBLOG("monitor: DisplayPort on port %u, its AUX channel has no power (%08x)", port, rd(0x45444)); return; }
        gAux = xifbAuxOf(port);
        uint8_t rev = 0, down = 0, sinks = 0;
        if (!xifbDpcd(0x000, &rev, false) || !rev) { XIFBLOG("monitor: DisplayPort on port %u, AUX %05x gives no answer", port, gAux); return; }
        xifbDpcd(0x005, &down, false); xifbDpcd(0x200, &sinks, false); xifbDpcd(0x160, &fExtDsc, false);
        fExt.port = port; fExt.branch = down & 1; fDdi = xifbDdiOf(port); linkRead(); fPnl.tp = rd(0x60540) & ~(1u << 30); fPnl.ddi = rd(fDdi);
        XIFBLOG("monitor: DisplayPort on port %u%s, AUX %05x, rev %02x, rate %02x lanes %02x, sinks %02x, compressed %02x, hot plug %d (%08x %08x), func %08x ddi %08x tp %08x", port,
                fExt.branch ? " through a converter" : "", gAux, rev, fPnlDpcd[0], fPnlDpcd[1], sinks, fExtDsc, xifbHpdLive(port, rd(0x44470), rd(0xc4000)), rd(0x44470), rd(0xc4000), rd(0x60400), fPnl.ddi, rd(0x60540));
    }
    void extArm() { uint64_t dl; clock_interval_to_deadline(2000, kMillisecondScale, &dl); thread_call_enter_delayed(fExtCall, dl); }
    void extStart() {
        if (!fExt.port || !(fPnlDpcd[1] & 0x1f)) return;
        fExtCall = thread_call_allocate(&XeGfxIntelFramebuffer::extFire, this); if (fExtCall) extArm();
    }
    static void extFire(thread_call_param_t p, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)p;
        // also while the display sleeps, which leaves a monitor's pipe running: behind a converter nothing later tells that it was away
        if (me->fPwrState > 0) {
            IOLockLock(me->fPowerLock);
            if (me->fPwrState > 0 && (me->rd(XIFB_TRANSCONF) >> 30) == 3 && !(me->rd(0x45504) & 0xb)) me->extLook();
            IOLockUnlock(me->fPowerLock);
        }
        me->extArm();
    }
    uint32_t extState() {                                            // DPCD 202-204: two lanes, two lanes, aligned
        uint8_t st[3] = {}; for (unsigned i = 0; i < 3; i++) xifbDpcd(0x202 + i, &st[i], false);
        return st[0] | st[1] << 8 | (uint32_t)st[2] << 16;
    }
    bool extOk(uint32_t st) const {
        for (unsigned l = 0; l < (fPnlDpcd[1] & 0x1f); l++) if ((st >> 4 * l & 7) != 7) return false;
        return st >> 16 & 1;
    }
    void extLook() {
        uint8_t rev = 0, sinks = 0; const bool answers = xifbDpcd(0x000, &rev, false) && rev && (!fExt.branch || xifbDpcd(0x200, &sinks, false)), room = fExtLogs < 200;
        const uint32_t st = answers ? extState() : 0;
        const XifbExt::Do what = fExt.look(answers, sinks & 0x3f, extOk(st), st);
        const bool say = room && what != XifbExt::NOTHING && fExt.tries <= 5; if (say) fExtLogs++;   // a monitor that never trains is told of five times
        if (what == XifbExt::WENT && say) XIFBLOG("monitor: %s (hot plug %08x %08x)", answers ? "none behind the converter" : "no answer", rd(0x44470), rd(0xc4000));
        if (what == XifbExt::BACK && say) XIFBLOG("monitor: it answers again, its link still stands");
        if (what != XifbExt::TRAIN) return;
        // i915 intel_ddi_prepare_link_retrain(): port and pattern off, then from the start with the pipe running and the port still chosen
        // in 60400h. Error correction (FEC, 60540h bit 30) goes off last and comes back last, and only for a compressed picture, which
        // needs it: the firmware turns it on for others too, and the monitor has forgotten both without power
        const uint64_t t0 = mach_absolute_time(); const int was = fPanelErr; fPanelErr = 0; const uint32_t fec = 1u << 30;
        fPnl.tp |= rd(0x60540) & fec; portOff(); fPnl.tp &= ~fec; wr(0x60540, rd(0x60540) & ~fec);
        uint8_t b = fDsc; xifbDpcd(0x120, &b, true); if (fDsc) xifbDpcd(0x160, &fExtDsc, true);
        bool ok = sinkTrain(0); if (!ok) { portOff(); fPanelErr = 0; ok = sinkTrain(1); }
        const uint32_t tp = (fPnl.tp & ~(7u << 8)) | (1u << 31) | (3u << 8);
        wr(0x60540, tp); b = 0; xifbDpcd(0x102, &b, true); if (fDsc) wr(0x60540, tp | fec);
        fExt.done(ok, extState());
        if (say) XIFBLOG("monitor: its link was down (try %u, lanes %06x): trained again %s in %u ms (err %d, lanes %02x %02x align %02x, sinks %02x, hot plug %08x %08x, ddi %08x)", fExt.tries, st, ok ? "ok" : "FAILED",
                         msSince(t0), fPanelErr, fPanelSt[0], fPanelSt[1], fPanelSt[2], sinks, rd(0x44470), rd(0xc4000), rd(fDdi));
        fPanelErr = was;
    }
    // port buffer and training pattern off, wait for the buffer to go idle (intel_disable_ddi_buf)
    void portOff() {
        const XifbPanel &s = fPnl;
        wr(fDdi, s.ddi & ~(1u << 31)); wr(0x60540, s.tp & ~((1u << 31) | (7u << 8)));
        if (!waitReg(fDdi, 1u << 7, 1u << 7, 10)) XIFBLOG("panel: port buffer not idle (%08x)", rd(fDdi));
    }
    // panel power off (intel_pps_off): power, reset, forced VDD and backlight enable all off; wait for "off, idle"
    void ppsOff() {
        wr(0xc7204, rd(0xc7204) & ~(1u | 2u | 4u | 8u));
        if (!waitReg(0xc7200, (1u << 31) | (3u << 28), 0, 5000)) XIFBLOG("panel: power not off (%08x)", rd(0xc7200));
    }
    void portPanelOff() { portOff(); ppsOff(); }
    bool panelUp() {
        if (!fPanelOff) return true;
        const uint64_t t0 = mach_absolute_time();
        const XifbPanel &s = fPnl;
        // eDP T12: at least 500 ms with the panel off before it goes on again (the firmware's PPS delays are near zero)
        { const uint32_t off = msSince(fPanelOffAt); if (off < 500) IOSleep(500 - off); }
        if (fPower & XIFB_PW_DC) dcSet(0);                          // out of DC5/DC6 before touching the display
        LostIo lost = { this };
        const bool cut = xifbPowerCut(lost, fSeqKept);              // never in a sleep that keeps the power, DC9 included
        // Where the sleep went through DC9 dc9Up() has done it before the wells. Else they are on, as when i915 leaves DC5/DC6
        // (gen9_disable_dc_states); before the PLL and the lanes either way
        if (gRestore & 2) lostPhy(xifbPhyRestore(lost, fPhyKept, fSeqKept));
        if (!cut && xifbPhyGone(lost, fPhyKept)) XIFBLOG("panel: the port's PHY lost its set-up in a sleep that kept the power: left alone");
        // AUX A and DDI A IO power wells requested by the driver (the WEX lesson: without AUX A power the sink is mute)
        wr(0x45444, rd(0x45444) | 2u); wr(0x45454, rd(0x45454) | 2u);
        waitReg(0x45444, 1u, 1u, 10); waitReg(0x45454, 1u, 1u, 10);
        // PLL: power, settings, enable, lock (icl_pll_enable)
        wr(pllEn(s.dpll), rd(pllEn(s.dpll)) | (1u << 27));
        if (!waitReg(pllEn(s.dpll), 1u << 26, 1u << 26, 5)) fPanelErr = 2;
        wr(pllCfg0(s.dpll), s.cfg0); wr(pllCfg1(s.dpll), s.cfg1); (void)rd(pllCfg1(s.dpll));
        wr(pllEn(s.dpll), rd(pllEn(s.dpll)) | (1u << 31));
        if (!waitReg(pllEn(s.dpll), 1u << 30, 1u << 30, 5)) fPanelErr = 3;
        if (gRestore & 1) lostSeq(xifbPpsRestore(lost, fSeqKept));
        sinkOn();
        // timings, M/N, pipe and plane registers back (count the ones DC5/DC6 lost)
        fPanelRegFix = 0;
        for (unsigned i = 0; i < sizeof(kPnlRegs) / sizeof(kPnlRegs[0]); i++) {
            if (rd(kPnlRegs[i]) != fPnlRegv[i]) { fPanelRegFix++; if (fPanelRegFix <= 4) XIFBLOG("panel: %05x lost %08x -> %08x", kPnlRegs[i], fPnlRegv[i], rd(kPnlRegs[i])); }
            wr(kPnlRegs[i], fPnlRegv[i]);
        }
        if (fDc13Pipe) {                                             // display 13 back from DC9: the pipe's other settings
            Dc13Io io = { this }; const uint32_t was = fDc13.lost;
            xifbDc13Pipe(io, fDc13); fDc13Pipe = false; XIFBLOG("panel: %u more pipe settings written back", fDc13.lost - was);
        }
        if (const uint32_t sc = xifbScalerRestore(lost, s.sc)) XIFBLOG("panel: the scaler was lost in the sleep (%02x), given back: %08x size %08x", sc, rd(XIFB_PS_CTRL), rd(XIFB_PS_SIZE));
        if (const uint32_t pi = gRestore & 8 ? xifbPipe12Restore(lost, s.p12) : 0) XIFBLOG("panel: bus credits and line time lost in the sleep (%x), given back: %08x %08x", pi, rd(kXifbPipe12[0]), rd(kXifbPipe12[1]));
        // for a report: after a power cut only, or when asked for (16). An ordinary sleep changes three of them, with no harm known
        if (cut || gRestore & 16) for (unsigned i = 0; i < 14; i++) if (const uint32_t v = rd(kPnlOther[i]); v != s.other[i] && fOtherLogs < 28) { fOtherLogs++; XIFBLOG("panel: %05x is %08x after the sleep, was %08x: left as it is", kPnlOther[i], v, s.other[i]); }
        if (isDisplay13()) {                                         // not a setting given back: without it no frame starts, so not in gRestore
            Dc13Io io = { this };
            if (const uint32_t c2 = xifbCmtgLeave(io)) XIFBLOG("panel: the timing generator the firmware used (CMTG) is off: the transcoder runs on its own timing, %08x -> %08x", c2, rd(kXifbFuncCtl2));
        }
        recoveryOff("before the pipe runs");
        // port clock on, from the PLL the firmware chose, transcoder clock, transcoder function set up but not enabled. A power cut takes
        // the choice too and leaves PLL 0: a panel on PLL 1 stayed dark (i915 icl_ddi_combo_enable_clock(): the choice, then the gate)
        if ((rd(0x164280) & 3u) != s.dpll) wr(0x164280, (rd(0x164280) & ~3u) | s.dpll);
        wr(0x164280, rd(0x164280) & ~(1u << 10)); wr(0x46140, s.clk); wr(0x60400, s.func & ~(1u << 31));
        const int before = fPanelErr; bool trained = sinkTrain(0);
        // Once more with the panel's power off in between, and set up from nothing: i915 also gives a link that fails a second whole mode set before it gives up
        // (intel_dp_start_link_train, seq_train_failures). Then a last time with all the panel had been told while it had a picture. Not on a mux:
        // xifb_mux.h has its own second try, and the panel may be away
        for (unsigned how = 1; !trained && !fMux.foreign && how <= (fPanelSink ? 2u : 1u); how++) {
            XIFBLOG("panel: the link did not train (err %d, lanes %02x %02x align %02x, %s in %u ms): %s, after 500 ms without power", fPanelErr,
                    fPanelSt[0], fPanelSt[1], fPanelSt[2], fPanelSink ? "answered" : "no answer", fPanelAuxMs, how == 1 ? "once more" : "a last time");
            portPanelOff(); IOSleep(500);
            fPanelErr = before; fPanelAgain++; sinkOn(); trained = sinkTrain(how);
        }
        if (!trained) panelWhy();
        // normal pixels; the sink out of training (intel_dp_stop_link_train)
        wr(0x60540, (s.tp & ~(7u << 8)) | (1u << 31) | (3u << 8));
        { uint8_t b = 0; xifbDpcd(0x102, &b, true); }
        // transcoder function, transcoder, plane (hsw_crtc_enable)
        wr(0x60400, s.func);
        wr(XIFB_TRANSCONF, s.conf);
        if (!waitReg(XIFB_TRANSCONF, 1u << 30, 1u << 30, 100)) { if (!fPanelErr) fPanelErr = 6; }
        // DC9 takes the plane's address as well: 0 is then not a picture, and the next flip would keep it as the firmware's own
        const uint32_t at = rd(XIFB_P1_SURF), surf = at ? at : fArmedSurf ? fArmedSurf : s.surf;
        if (!fBlank) wr(XIFB_P1_CTL, tileNow(s.p1));
        if (!fBlank || surf != at) wr(XIFB_P1_SURF, surf);
        const bool cur = (gRestore & 4) && lostCursor();             // DC9 takes it too; without this it is back only when the mouse moves
        // backlight on after the backlight-on delay (T8): PWM, then the panel's backlight enable
        IOSleep(50);
        if (fBlAux.kind) {                                           // over AUX the other way round: the panel must be lit to take them
            wr(0xc7204, rd(0xc7204) | 4u); IOSleep(20); if (fBlDark) { BlAux a; fBlAux.shade(a); } else blAuxOn(s.blduty);
        } else {
            if ((gRestore & 1) && pwmReg()) lostSeq(xifbPwmRestore(lost, fSeqKept, fBlCtl));
            if ((gRestore & 32) && fPanelSink) {
                MuxAux a;
                if (const uint32_t bl = xifbPnlBlRestore(a, fPnlBl)) {
                    fPnlBlN++; XifbPnlBl p = fPnlBl; const uint32_t left = xifbPnlBlRestore(a, p);
                    XIFBLOG("panel: it had forgotten its brightness settings (%02x: 721 %02x, level %02x%02x, enable %02x), given back: 721 %02x, enable %02x%s", bl,
                            fPnlBl.now[2], fPnlBl.now[3], fPnlBl.now[4], fPnlBl.now[5], fPnlBl.v[2], fPnlBl.v[5], left ? ", but not all of it stayed" : "");
                }
            }
            if (!fBlDark) wr(fBlCtl + 8, s.blduty);
            wr(fBlCtl, s.blctl); wr(0xc7204, rd(0xc7204) | 4u);
        }
        fPanelOff = false; fPanelUpMs = msSince(t0);
        if (!trained && !fPanelErr) fPanelErr = 5;
        fPsrLate = fMux.state == XIFB_MUX_BACK && (fPower & XIFB_PW_PSR);
        if (!fPsrLate) psrAllow();
        XIFBLOG("panel: on in %u ms, training %s (cr %u eq %u, lanes %02x %02x align %02x), err %d, transcoder %08x", fPanelUpMs,
                trained ? "ok" : "FAILED", fPanelCr, fPanelEq, fPanelSt[0], fPanelSt[1], fPanelSt[2], fPanelErr, rd(XIFB_TRANSCONF));
        if (fLostSeq || fLostPhy || cur)
            XIFBLOG("panel: given back after the sleep: power sequencer and PWM %x, PHY %03x%s%s", fLostSeq, fLostPhy,
                    fLostPhy && xifbPhyLost(lost, fPhyKept) ? " (not all of it stayed)" : "", cur ? ", cursor" : "");
        return trained;
    }
    // display core down / up for system sleep (XIFB_PW_DC9), with fPowerLock held
    struct XifbDc9 { uint32_t dc, w1, w2, a1, a2, d1, d2, cdctl, cdpll, db0, db1; };
    XifbDc9 fDc9 = {}; bool fDc9On = false; uint32_t fDc9Count = 0, fDc9Err = 0, fDc9After[4] = {};
    static constexpr uint32_t kReq = 0xAAAAAAAAu;                     // request bits of a PWR_WELL_CTL register
    // display 13: the sequence of xifb_dc13.h on this framebuffer's registers
    struct Dc13Io { XeGfxIntelFramebuffer *f; uint32_t rd(uint32_t r) { return f->rd(r); } void wr(uint32_t r, uint32_t v) { f->wr(r, v); } void us(uint32_t n) { IODelay(n); } };
    XifbDc13 fDc13 = {}; bool fDc13Pipe = false;
    void dc13Down() {
        Dc13Io io = { this };
        dcSet(0); if (rd(0x80000)) dmcHandlersOff();                    // only a loaded DMC program has handlers
        fDc9On = xifbDc13Down(io, fDc13, fColOn); fDc9Err = fDc13.err;
        if (!fDc9On) { XIFBLOG("power: display core stays up in this sleep (reason %x)", fDc9Err); return; }
        for (unsigned i = 0; i < 4; i++) fDc9After[i] = fDc13.after[i];
        fDc9Count++;
    }
    void dc13Up() {
        Dc13Io io = { this };
        xifbDc13Up(io, fDc13, gRestore & 2 ? &fPhyKept : nullptr, &fSeqKept); lostPhy(fDc13.phyLost); fDc9Err = fDc13.err; fDc9On = false; fDc13Pipe = true;
        XIFBLOG("power: display core back from DC9 (display 13), wells %08x fuses %08x cdclk %08x/%08x dbuf %08x %08x %08x %08x, %u settings lost, err %x",
                rd(0x45404), rd(XIFB_FUSE_STATUS), rd(0x46070), rd(0x46000), rd(0x45008), rd(0x44fe8), rd(0x44300), rd(0x44304), fDc13.lost, fDc9Err);
    }
    void dc9Down() {
        if (isDisplay13()) { dc13Down(); return; }
        XifbDc9 &d = fDc9;
        d.dc = rd(0x45504); d.w1 = rd(0x45400); d.w2 = rd(0x45404); d.a1 = rd(0x45440); d.a2 = rd(0x45444);
        d.d1 = rd(0x45450); d.d2 = rd(0x45454); d.cdctl = rd(0x46000); d.cdpll = rd(0x46070); d.db0 = rd(XIFB_DBUF_S0); d.db1 = rd(XIFB_DBUF_S1);
        fDc9Err = 0;
        dcSet(0); dmcHandlersOff();
        // the wells above power well 1 one by one, the last one first; none is held here with XIFB_PW_WELLS
        for (unsigned i = 4; i > 0; i--) {
            const uint32_t q = 2u << (2 * i); if (!((d.w1 | d.w2) & q)) continue;
            wr(0x45404, rd(0x45404) & ~q); wr(0x45400, rd(0x45400) & ~q);
            if (!waitReg(0x45404, q >> 1, 0, 10)) fDc9Err |= 8;
        }
        if (!dbufSlice(XIFB_DBUF_S1, false)) fDc9Err |= 1;
        if (!dbufSlice(XIFB_DBUF_S0, false)) fDc9Err |= 2;
        wr(0x46070, rd(0x46070) & ~(1u << 31));
        if (!waitReg(0x46070, 1u << 30, 0, 2)) fDc9Err |= 4;
        // AUX and DDI IO wells, then power well 1 (and 2+ if any), driver and BIOS requests
        wr(0x45444, rd(0x45444) & ~kReq); wr(0x45440, rd(0x45440) & ~kReq);
        wr(0x45454, rd(0x45454) & ~kReq); wr(0x45450, rd(0x45450) & ~kReq);
        wr(0x45404, rd(0x45404) & ~kReq); wr(0x45400, rd(0x45400) & ~kReq);
        if (!waitReg(0x45404, 1u, 0, 10)) fDc9Err |= 8;
        wr(0x45504, (rd(0x45504) & ~3u) | 8u);                          // DC9
        fDc9After[0] = rd(0x45404); fDc9After[1] = rd(0x45504); fDc9After[2] = rd(0x46070); fDc9After[3] = rd(XIFB_DBUF_S0);
        fDc9On = true; fDc9Count++;
    }
    void dc9Up() {
        if (!fDc9On) return;
        if (isDisplay13()) { dc13Up(); return; }
        const XifbDc9 &d = fDc9;
        wr(0x45504, rd(0x45504) & ~8u);                                 // DC9 off
        // i915 icl_display_core_init(): the combo PHYs, then PW_1. Only reads unless the power was cut
        if (gRestore & 2) { LostIo io = { this }; lostPhy(xifbPhyRestore(io, fPhyKept, fSeqKept)); }
        wr(0x45400, rd(0x45400) | (d.w1 & 2u)); wr(0x45404, rd(0x45404) | (d.w2 & 2u));
        if (!waitReg(0x45404, 1u, 1u, 10)) fDc9Err |= 0x10;
        for (int t = 0; t < 100 && !(rd(XIFB_FUSE_STATUS) & (1u << 26)); t++) IODelay(10);   // PG1 distribution done
        wr(0x45440, rd(0x45440) | (d.a1 & kReq)); wr(0x45444, rd(0x45444) | (d.a2 & kReq));
        wr(0x45450, rd(0x45450) | (d.d1 & kReq)); wr(0x45454, rd(0x45454) | (d.d2 & kReq));
        waitReg(0x45444, d.a2 & (kReq >> 1), d.a2 & (kReq >> 1), 10); waitReg(0x45454, d.d2 & (kReq >> 1), d.d2 & (kReq >> 1), 10);
        if (d.cdpll & (1u << 31)) {                                     // bxt_de_pll_enable: ratio, then enable, lock
            wr(0x46070, d.cdpll & ~(1u << 31)); wr(0x46070, d.cdpll | (1u << 31));
            if (!waitReg(0x46070, 1u << 30, 1u << 30, 2)) fDc9Err |= 0x20;
        }
        wr(0x46000, d.cdctl);
        if ((d.db0 & (1u << 31)) && !dbufSlice(XIFB_DBUF_S0, true)) fDc9Err |= 0x40;
        if ((d.db1 & (1u << 31)) && !dbufSlice(XIFB_DBUF_S1, true)) fDc9Err |= 0x80;
        for (unsigned i = 1; i < 5; i++) {                              // the other wells, each once the one below it is up
            const uint32_t q = 2u << (2 * i); if (!((d.w1 | d.w2) & q)) continue;
            wr(0x45400, rd(0x45400) | (d.w1 & q)); wr(0x45404, rd(0x45404) | (d.w2 & q));
            if (!waitReg(0x45404, q >> 1, q >> 1, 10)) fDc9Err |= 0x10;
            for (int t = 0; t < 100 && !(rd(XIFB_FUSE_STATUS) & (1u << (26 - i))); t++) IODelay(10);
        }
        if (fPower & XIFB_PW_DCPR) wr(XIFB_DCPR2, rd(XIFB_DCPR2) | 0x0f000000u);
        if (fPower & XIFB_PW_DMC) { fDmcResult = dmcLoad(); if (fDmcResult) fDc9Err |= 0x100; }
        fDc9On = false;
        XIFBLOG("power: display core back from DC9, wells %08x cdclk %08x/%08x dbuf %08x %08x, err %x", rd(0x45404), rd(0x46070),
                rd(0x46000), rd(XIFB_DBUF_S0), rd(XIFB_DBUF_S1), fDc9Err);
    }
    bool fRefclkSet = false; uint32_t fRefclkSaved = 0, fRefclkCount = 0, fRefclkRead = 0;
    void refclkSet(bool on) {
        if (!fPowerLock) return;
        IOLockLock(fPowerLock);
        if (on && !fRefclkSet && (fPower & XIFB_PW_DC9)) dc9Down();
        if (on && !fRefclkSet) {
            fRefclkSaved = rd(XIFB_SCHICKEN1);
            wr(XIFB_SCHICKEN1, fRefclkSaved | (1u << 7)); fRefclkRead = rd(XIFB_SCHICKEN1);
            fRefclkSet = true; fRefclkCount++;
        } else if (!on && fRefclkSet) {
            wr(XIFB_SCHICKEN1, (rd(XIFB_SCHICKEN1) & ~(1u << 7)) | (fRefclkSaved & (1u << 7)));
            fRefclkSet = false;
            dc9Up();
        }
        IOLockUnlock(fPowerLock);
    }
    void panelSet(bool down) {
        if (!fPowerLock) return;
        IOLockLock(fPowerLock);
        if (down) panelDown(); else panelUp();
        IOLockUnlock(fPowerLock);
    }
    // What xifb_mux.h asks for. One thread call does everything, so two requests never overlap; fMuxLock keeps display sleep
    // and wake out of the parts that touch the panel.
    IOLock *fMuxLock = nullptr; thread_call_t fMuxCall = nullptr, fMuxBackCall = nullptr, fMuxWatchCall = nullptr;
    volatile uint8_t fMuxWant = 0; bool fMuxTimed = false, fMuxStays = false;   // the mode asked for, 0 for "here"; comes back by itself; confirmed over there
    struct { IOFBInterruptProc proc; OSObject *target; void *ref; } fConn = {};
    volatile uint32_t fMuxAsked = 0; uint64_t fFlipAsk = 0, fMuxHereAt = 0; uint32_t fMuxTold = 0;
    struct MuxIo {
        XeGfxIntelFramebuffer *f;
        void lock() { IOLockLock(f->fMuxLock); }
        void unlock() { IOLockUnlock(f->fMuxLock); }
        bool powered() { return f->fPwrState == 2; }
        bool ready() { return powered() && !f->fWsAsleep && f->fConn.proc && !f->fPanelOff && !f->fBlank && f->panelCapable(); }
        bool panelOff() { return f->fPanelOff; }
        bool sink() { return f->fPanelSink; }
        uint32_t pw = 0;
        bool down(bool again) {
            IOLockLock(f->fPowerLock);
            if (again) f->fPower = pw;                               // panelUp() gives self refresh up when the panel does not answer
            const bool r = f->panelDown();
            IOLockUnlock(f->fPowerLock); return r;
        }
        bool up() {
            IOLockLock(f->fPowerLock); pw = f->fPower; const bool r = f->panelUp(); IOLockUnlock(f->fPowerLock);
            f->scalerFixWake();
            return r;
        }
        bool quiet() {
            IOLockLock(f->fPowerLock);
            if (f->fPower & XIFB_PW_DC) f->dcSet(0);
            if (f->fPower & XIFB_PW_PSR) f->psrDisable();
            f->panelRead();
            IOLockUnlock(f->fPowerLock);
            return true;
        }
        void hold(bool on) { f->scanoutHold(on, "the other GPU's turn"); if (!on) f->fMuxHereAt = mach_absolute_time(); }
        bool late() { return f->fPsrLate; }
        bool asked() { return f->fMuxWant != 0; }
        // a frame asked for since the panel came back, and half a second more for the rest of the desktop
        bool frames(uint32_t most) {
            const uint64_t t0 = mach_absolute_time(); uint64_t first = 0;
            while (msSince(t0) < most) {
                if (asked() || !powered()) return false;
                if (!first && f->fFlipAsk > f->fMuxHereAt) first = mach_absolute_time();
                if (first && msSince(first) >= 500) break;
                IOSleep(20);
            }
            return true;
        }
        void selfRefresh(bool on) {
            IOLockLock(f->fPowerLock);
            if (on) { uint8_t e = 7; xifbDpcd(0x2006, &e, true); f->psrAllow(); }   // errors kept from the other GPU's time are not ours
            else { if (f->fPower & XIFB_PW_DC) f->dcSet(0); f->psrDisable(); }
            IOLockUnlock(f->fPowerLock);
        }
        bool selfOn() { return f->fPower & XIFB_PW_PSR; }
        bool selfStuck() { IOLockLock(f->fPowerLock); const bool r = f->psrStuck(); IOLockUnlock(f->fPowerLock); return r; }
        void selfNever() { IOLockLock(f->fPowerLock); f->fPower &= ~(XIFB_PW_PSR | XIFB_PW_DC); IOLockUnlock(f->fPowerLock); }
        void tell() { f->fMuxAsked = 0; f->fMuxTold++; if (f->fConn.proc) f->fConn.proc(f->fConn.target, f->fConn.ref); }
        // IOGraphics has asked about the connection again and no frame came for 100 ms, at most 2 s. No longer than that:
        // macOS puts a display change off by 1 s, and a panel lit by the other GPU within it costs one round of setting displays up, not two
        uint32_t letGo() {
            const uint64_t t0 = mach_absolute_time(); uint32_t ms;
            while ((ms = msSince(t0)) < 2000 && (ms < 100 || !f->fMuxAsked || msSince(f->fFlipAsk) < 100)) IOSleep(10);
            return ms;
        }
        int side() { return f->fMuxAcpi.side(); }
        int mode() { return f->fMuxAcpi.mode(); }
        bool turn(int to) { return f->fMuxAcpi.turn(to); }
        void wait(uint32_t ms) { IOSleep(ms); }
        // a NullMoth with this sysctl lights the built-in panel (0) or lets it go (1), and one that also knows 2 (get ready)
        // returns only when that is done, or could not be; others are not told
        bool tellNv(int v) { return !sysctlbyname("debug.nvrmfb_mux", nullptr, nullptr, &v, sizeof v); }
        int shows() { int v = -1; size_t n = sizeof v; return sysctlbyname("debug.nvrmfb_panel_lit", &v, &n, nullptr, 0) ? -1 : v; }
        bool prepare() { return tellNv(2); }
        bool other(bool takes) { return tellNv(takes ? 0 : 1); }
    };
    XifbMuxAcpi fMuxAcpi; bool fMuxLooked = false; uint32_t fMuxRetry = 0;
    void muxLook() {   // read only
        OSString *ours = getProvider() ? OSDynamicCast(OSString, getProvider()->getProperty("acpi-path")) : nullptr;
        if (fMuxAcpi.find(ours ? ours->getCStringNoCopy() : nullptr)) { const int sd = fMuxAcpi.side(), md = fMuxAcpi.mode(); muxSwitchNote(sd, md); }
        else note("XeFBMuxSwitch", "%s", fMuxAcpi.why);
        fMuxLooked = true;
    }
    void muxSwitchNote(int sd, int md) {
        static const char *const s_[] = { "unknown", "integrated GPU", "discrete GPU" }, *const m_[] = { "unknown", "integrated only", "discrete only", "hybrid", "dynamic" };
        note("XeFBMuxSwitch", "points to: %s, firmware mode: %s, %s", s_[sd], m_[md], fMuxAcpi.path);
    }
    void muxNote() {
        static const char *const st[] = { "here", "leaving", "away", "coming back" };
        note("XeFBMux", "%s, error %d (mode %u, waited %u ms, tries %u, settings put back %u)", st[fMux.state & 3], fMux.err, fMux.mode,
             fMux.letGoMs, fMux.tries, fMuxFixed);
    }
    void muxTimer(int sec) {
        if (sec <= 0) return;
        uint64_t dl; clock_interval_to_deadline((uint32_t)sec, kSecondScale, &dl); thread_call_enter_delayed(fMuxBackCall, dl);
    }
    void muxWatchArm() { uint64_t dl; clock_interval_to_deadline(XIFB_MUX_WATCH_MS, kMillisecondScale, &dl); thread_call_enter_delayed(fMuxWatchCall, dl); }
    static void muxWatchFire(thread_call_param_t me_, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_; XifbMux &m = me->fMux; MuxIo io = { me };
        if (m.state == XIFB_MUX_HERE || !m.moved) return;            // over: the next change starts it again
        if (xifbMuxWatch(io, m)) {
            XIFBLOG("mux: the other GPU has not shown a picture for %u s: taken back", XIFB_MUX_WATCH_MS * XIFB_MUX_WATCH_DARK / 1000);
            me->muxAsk(0, true);
        }
        me->muxWatchArm();
    }
    // Comes back by itself: asked for by hand, or the mux moved. Nothing here can tell whether the other GPU lit the panel, so
    // whoever sees the picture confirms it by asking for the same again
    bool muxComesBack() const { return fMuxTimed || fMux.moved; }
    static void muxRun(thread_call_param_t me_, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_; XifbMux &m = me->fMux;
        MuxIo io = { me }; const uint8_t want = me->fMuxWant; const bool turned = m.moves;   // cleared once the panel is back
        if (!me->fMuxLooked || (want > XIFB_MUX_LINK && !me->fMuxAcpi.dev)) me->muxLook();
        if (want && m.state == XIFB_MUX_HERE) {
            if (want > XIFB_MUX_LINK ? xifbMuxGo(io, m, want - XIFB_MUX_LINK) : xifbMuxLeave(io, m, want)) { if (me->fMuxWant == want) me->fMuxWant = 0; }
            else if (me->muxComesBack()) me->muxTimer(gMuxBackS);
        } else if (want && m.state == XIFB_MUX_AWAY && m.moved && io.side() == XIFB_MUX_IGPU) {
            XIFBLOG("mux: the firmware moved it back");              // looked at after each wake
            me->fMuxWant = 0;
        } else if (!want && m.state == XIFB_MUX_AWAY) {
            thread_call_cancel(me->fMuxBackCall);
            const bool ours = m.moves; const int e = xifbMuxReturn(io, m);
            // Still away. With the mux back here and no answer nobody else shows a picture, so it is tried again for a minute;
            // where somebody else moves the mux, only a change with a time limit is. Asleep: powerBody() asks at the wake
            if ((e == XIFB_MUX_ENOPANEL || e == XIFB_MUX_EMOVE) && !me->fMuxWant) {
                me->fMuxWant = m.mode;
                if (ours && e == XIFB_MUX_ENOPANEL) { if (me->fMuxRetry++ < 12) me->muxTimer(5); }
                else if (me->muxComesBack()) me->muxTimer(gMuxBackS);
            }
        } else { me->muxSettle(io); return; }
        me->muxNote();
        if (m.state == XIFB_MUX_AWAY && m.moved) me->muxWatchArm();
        if (turned || m.moves || want > XIFB_MUX_LINK) me->muxSwitchNote(me->fMuxAcpi.lastSide, me->fMuxAcpi.lastMode);
        if (!me->fMuxWant != (m.state == XIFB_MUX_HERE) && m.err != XIFB_MUX_EASLEEP) thread_call_enter(me->fMuxCall);
        me->muxSettle(io);
    }
    void muxSettle(MuxIo &io) {
        if (!fPsrLate || fMux.state != XIFB_MUX_HERE) return;
        xifbMuxSettle(io, fMux);
        note("XeFBMuxSelfRefresh", "%s after the way back, panel state %u, errors %02x, stuck %u times, pipe status %08x",
             fPsrLate ? "still off" : (fPower & XIFB_PW_PSR) ? "on" : "off", fPsrSinkSt & 7, fPsrSinkErr, fMux.stuck, rd(XIFB_PIPE_STATUS));
    }
    static void muxTimeUp(thread_call_param_t me_, thread_call_param_t) { ((XeGfxIntelFramebuffer *)me_)->muxAsk(0, true); }
    IOReturn muxAsk(uint32_t mode, bool timed) {
        if (!fMuxOn) return kIOReturnUnsupported;
        if (mode > 2 * XIFB_MUX_LINK) return kIOReturnBadArgument;
        // whoever moves the mux decides when it comes back; asked for again once there: the picture was seen, it stays
        fMuxStays = mode > XIFB_MUX_LINK && fMux.away() && fMux.moved;
        if (!timed || fMuxStays) thread_call_cancel(fMuxBackCall);
        if (mode) fMuxRetry = 0;
        fMuxTimed = timed; fMuxWant = (uint8_t)mode;
        thread_call_enter(fMuxCall);
        return kIOReturnSuccess;
    }
    int muxInfo(char *b, size_t n) {
        static const char *const st[] = { "here", "leaving", "away", "coming back" };
        int o = snprintf(b, n, "panel %s, asked for %s, error %d | mode %u, let go %u back %u, waited %u ms, tries %u | told %u, asked %u, online %d, "
                         "handler %d | self refresh %s, stuck %u | switch %s, points to %d, firmware mode %d, moved %d, other driver told %d | panel power %s, link error %d, off %u ms on %u ms, answers %d | settings %02x put back %u:",
                         st[fMux.state & 3], !fMuxWant ? "here" : fMuxStays ? "the other GPU to stay" : "the other GPU", fMux.err, fMux.mode, fMux.leaves, fMux.backs, fMux.letGoMs,
                         fMux.tries, fMuxTold, fMuxAsked, !fMux.offline, fConn.proc != nullptr, fPsrLate ? "waits for frames" : (fPower & XIFB_PW_PSR) ? "allowed" : "off", fMux.stuck, fMuxAcpi.dev ? fMuxAcpi.path : fMuxAcpi.why, fMuxAcpi.lastSide,
                         fMuxAcpi.lastMode, fMux.moved, fMux.told, fPanelOff ? "off" : "on", fPanelErr, fPanelDownMs,
                         fPanelUpMs, fPanelSink, fMuxSink.valid, fMuxFixed);
        for (unsigned i = 0; i < XIFB_MUX_DPCDS; i++) o += snprintf(b + o, n - o, " %03x=%02x", kXifbMuxDpcd[i], fMuxSink.v[i]);
        return o;
    }
    static void panelTest(thread_call_param_t me_, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_;
        if (me->fMux.state != XIFB_MUX_HERE) return;
        me->panelSet(true);
        IOSleep(me->fPanelTestS * 1000);
        me->panelSet(false);
    }
    void wmWrite(uint32_t v) {
        unsigned top = v & XIFB_PW_WM ? fWmTop : 0;
        if (((v >> 8) & 15) && ((v >> 8) & 15) < top) top = (v >> 8) & 15;
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        for (unsigned i = 1; i < fWmLevels; i++) wr(XIFB_CUR_WM0 + 4 * i, i <= top ? fWmC[i] : 0);
        if (fCurDdb) wr(XIFB_CUR_BASE, rd(XIFB_CUR_BASE));
        for (unsigned i = 1; i < fWmLevels; i++) wr(XIFB_P1_WM0 + 4 * i, i <= top ? fWmP[i] : fWm0P ? 0 : fWmFw[i]);   // the firmware's levels are for its own picture
        wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
    }
    // intel_dmc_load_program() for the main DMC. 0 = loaded and read back; 1 = a DC state is enabled (someone else owns the
    // DMC), 2 = the program did not read back
    int fDmcResult = -1;
    uint32_t fFwWells = 0;
    // --- black screen for a test (XIFB_PW_BLANK) ---
    // plane 1 off and armed; the cursor off under fCurLock, and curRegs() keeps it off while fBlank. Restored as it was
    bool fBlank = false; uint32_t fBlankCtl = 0; thread_call_t fBlankCall = nullptr;
    void blank(bool on) {
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        if (on) { fBlankCtl = rd(XIFB_P1_CTL); fBlank = true; wr(XIFB_P1_CTL, fBlankCtl & ~(1u << 31)); }
        else { fBlank = false; wr(XIFB_P1_CTL, tileNow(fBlankCtl)); }
        wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));
        if (fCurDdb) curRegs(fCurX, fCurY, fCurVis && fCurImg);
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        if (on) { uint64_t dl; clock_interval_to_deadline(XIFB_BLANK_S, NSEC_PER_SEC, &dl); thread_call_enter_delayed(fBlankCall, dl); }
        else thread_call_cancel(fBlankCall);
        XIFBLOG("power: screen %s (plane %08x)", on ? "black for a test" : "back", rd(XIFB_P1_CTL));
    }
    static void blankEnd(thread_call_param_t me_, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_;
        me->powerSet(me->fPower & ~XIFB_PW_BLANK);
    }
    // --- memory points (XIFB_PW_QGV) ---
    // what the power controller says about the memory (ICL_PCODE_MEM_SUBSYSYSTEM_INFO): global info, then each QGV
    // point's clock (16.666 MHz units) and the PSF GV clocks, a byte each
    uint32_t fQgvGlobal = 0, fQgvDclk[8] = {}, fQgvPsf = 0, fQgvReq = 0, fQgvReply = 0; int fQgvTries = -1;
    bool qgvRead() {
        uint32_t g = 0;
        if (!xifbPcodeRead(0xd, &g)) return false;
        fQgvGlobal = g;
        const unsigned n = (g >> 8) & 0xf, np = (g >> 12) & 3;
        for (unsigned i = 0; i < n && i < 8; i++) { uint32_t v = 0; if (!xifbPcodeRead(0xd | (i << 16) | (1u << 8), &v)) return false; fQgvDclk[i] = v & 0xffff; }
        if (np) { uint32_t v = 0; if (!xifbPcodeRead(0xd | (2u << 8), &v)) return false; fQgvPsf = v; }
        return n > 0;
    }
    // ICL_PCODE_SAGV_DE_MEM_SS_CONFIG: the request is the mask of points the display forbids; retried until the reply
    // says both QGV and PSF are safe (skl_pcode_request; 200 tries here)
    bool qgvSet(bool all) {
        if (!qgvRead()) { XIFBLOG("power: no memory point info from the power controller"); return false; }
        const unsigned n = (fQgvGlobal >> 8) & 0xf, np = (fQgvGlobal >> 12) & 3;
        unsigned top = 0, ptop = 0;
        for (unsigned i = 1; i < n && i < 8; i++) if (fQgvDclk[i] > fQgvDclk[top]) top = i;
        for (unsigned i = 1; i < np; i++) if (((fQgvPsf >> (8 * i)) & 0xff) > ((fQgvPsf >> (8 * ptop)) & 0xff)) ptop = i;
        const uint32_t qall = (1u << n) - 1, pall = np ? (1u << np) - 1 : 0;
        fQgvReq = all ? 0 : ((qall & ~(1u << top)) & 0xff) | (np ? ((pall & ~(1u << ptop)) << 8) : 0);
        fQgvTries = 0;
        for (; fQgvTries < 200; fQgvTries++) {
            uint32_t r = fQgvReq;
            if (xifbPcodeRead(0xe, &r)) { fQgvReply = r; if ((r & 0xf) == 0) break; }
            IODelay(10);
        }
        XIFBLOG("power: memory points %s, request %03x reply %08x after %d tries (global %08x)", all ? "all allowed" : "fastest only",
                fQgvReq, fQgvReply, fQgvTries, fQgvGlobal);
        return fQgvTries < 200;
    }
    // --- DBUF (XIFB_PW_DBUF) ---
    // blocks per slice: display 12 has two slices, 2048 blocks in all and 4096 on Rocket Lake (i915 XE_D_DISPLAY, rkl)
    uint32_t dbufHalf() const { return (fDevice & 0xff00) == 0x4c00 ? 2048u : 1024u; }
    bool dbufMovable() {
        if (!isDisplay12() || isMtl() || !fCurDdb) return false;
        const uint32_t h = dbufHalf(), p = rd(XIFB_P1_BUF), c = rd(XIFB_CUR_BUF);
        static const uint32_t pipes[] = { 0x71008, 0x72008, 0x73008 };
        for (uint32_t t : pipes) if (rd(t) & 0x80000000u) return false;                   // only pipe A uses the DBUF
        return (p & 0xfffu) == h && ((c >> 16) & 0xfffu) == 2 * h - 1 && ((p >> 16) & 0xfffu) + 1u == (c & 0xfffu) &&
               (rd(XIFB_DBUF_S0) & (1u << 30)) && (rd(XIFB_DBUF_S1) & (1u << 30));
    }
    // one slice on or off as gen9_dbuf_slice_set() does: request, then the state within 10 us
    bool dbufSlice(uint32_t reg, bool on) {
        wr(reg, on ? rd(reg) | (1u << 31) : rd(reg) & ~(1u << 31));
        for (int t = 0; t < 10; t++) { if (!!(rd(reg) & (1u << 30)) == on) return true; IODelay(10); }
        return !!(rd(reg) & (1u << 30)) == on;
    }
    // down: both allocations one slice lower in the same frame (no block of the old and new ranges is shared), then the
    // second slice off. up: the slice on first, then back
    bool dbufMove(bool down) {
        const uint32_t d = dbufHalf() | (dbufHalf() << 16);
        if (!down && !dbufSlice(XIFB_DBUF_S1, true)) { XIFBLOG("power: DBUF slice 2 did not power up (%08x)", rd(XIFB_DBUF_S1)); return false; }
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        const uint32_t p = rd(XIFB_P1_BUF), c = rd(XIFB_CUR_BUF);
        wr(XIFB_P1_BUF, down ? p - d : p + d); wr(XIFB_CUR_BUF, down ? c - d : c + d);
        wr(XIFB_P1_SURF, rd(XIFB_P1_SURF)); wr(XIFB_CUR_BASE, rd(XIFB_CUR_BASE));
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        waitFrame(); waitFrame();
        if (down && !dbufSlice(XIFB_DBUF_S1, false)) XIFBLOG("power: DBUF slice 2 still on (%08x)", rd(XIFB_DBUF_S1));
        XIFBLOG("power: DBUF %s, plane %08x cursor %08x slices %08x %08x", down ? "on slice 1 only" : "back on slice 2", rd(XIFB_P1_BUF),
                rd(XIFB_CUR_BUF), rd(XIFB_DBUF_S0), rd(XIFB_DBUF_S1));
        return true;
    }
    // pipes B-D must be off: their transcoders live in wells 3-5 (tgl_power_wells_main)
    bool wellsOff() {
        static const uint32_t trans[] = { 0x71008, 0x72008, 0x73008 };
        for (uint32_t t : trans) if (rd(t) & 0x80000000u) return false;
        for (int i = 4; i >= 1; i--) {
            const uint32_t req = 2u << (2 * i);
            if (!(rd(XIFB_PWR_DRIVER) & req)) continue;
            wr(XIFB_PWR_DRIVER, rd(XIFB_PWR_DRIVER) & ~req);
            // ~1 ms as i915 waits; another requester (BIOS, DEBUG, KVMR) can keep the well on
            for (int t = 0; t < 100 && (rd(XIFB_PWR_DRIVER) & (1u << 2 * i)); t++) IODelay(10);
        }
        XIFBLOG("power: wells 2-5 released, driver %08x bios %08x", rd(XIFB_PWR_DRIVER), rd(0x45400));
        return true;
    }
    // hsw_power_well_enable(): first to last, each after the previous gate's fuses, up to 20 ms for the well
    void wellsRestore() {
        for (int i = 1; i <= 4; i++) {
            const uint32_t req = 2u << (2 * i);
            if (!(fFwWells & req) || (rd(XIFB_PWR_DRIVER) & req)) continue;
            for (int t = 0; t < 100 && !(rd(XIFB_FUSE_STATUS) & (1u << (27 - i))); t++) IODelay(10);
            wr(XIFB_PWR_DRIVER, rd(XIFB_PWR_DRIVER) | req);
            for (int t = 0; t < 2000 && !(rd(XIFB_PWR_DRIVER) & (1u << 2 * i)); t++) IODelay(10);
            for (int t = 0; t < 100 && !(rd(XIFB_FUSE_STATUS) & (1u << (26 - i))); t++) IODelay(10);
        }
        XIFBLOG("power: wells back as the firmware left them, driver %08x", rd(XIFB_PWR_DRIVER));
    }
    void dmcHandlersOff() {
        for (unsigned h = 0; h < 8; h++) { wr(0x8f034 + 4 * h, (3u << 16) | (1u << 8)); wr(0x8f004 + 4 * h, 0); }   // EDGE_0_1, FALSE
    }
    int dmcLoad() {
        const XifbDmcFw *f = xifbDmcFw(fDevice);
        if (!f) return 3;
        if (rd(0x45504) & 3) return 1;                                  // DC_STATE_EN: DC5/DC6 on
        dmcHandlersOff();
        for (uint32_t i = 0; i < f->words; i++) wr(f->start + 4 * i, f->prog[i]);
        for (uint32_t i = 0; i < f->words; i++) if (rd(f->start + 4 * i) != f->prog[i]) { dmcHandlersOff(); return 2; }
        for (uint32_t i = 0; i < f->mmios; i++) wr(f->mmio[i][0], f->mmio[i][1]);   // SSP, handlers (i915's rules applied)
        wr(0x45520, rd(0x45520) | 3u);                                  // DC_STATE_DEBUG: MASK_CORES | MASK_MEMORY_UP
        (void)rd(0x45520);
        XIFBLOG("power: DMC %u.%u loaded (%u words)", f->version >> 16, f->version & 0xffff, f->words);
        return 0;
    }
    int powerInfo(char *b, size_t n) {
        int o = snprintf(b, n, "set %x top %u of %u cursor %u blocks sagv %u us latency", fPower, fWmTop, fWmLevels, fCurBlocks, fSagvUs);
        for (unsigned i = 0; i < fWmLevels; i++) o += snprintf(b + o, n - o, " %u", fLat[i]);
        o += snprintf(b + o, n - o, " | plane");
        for (unsigned i = 0; i < XIFB_WM_LEVELS; i++) o += snprintf(b + o, n - o, " %08x", rd(XIFB_P1_WM0 + 4 * i));
        o += snprintf(b + o, n - o, " | cursor");
        for (unsigned i = 0; i < XIFB_WM_LEVELS; i++) o += snprintf(b + o, n - o, " %08x", rd(XIFB_CUR_WM0 + 4 * i));
        o += snprintf(b + o, n - o, " | buf %08x %08x arb %08x status %08x", rd(XIFB_P1_BUF), rd(XIFB_CUR_BUF), rd(0x45004), rd(XIFB_PIPE_STATUS));
        o += snprintf(b + o, n - o, " | clkreq %08x (firmware %08x) dcpr %08x %08x (firmware %08x) vblank mask %08x", rd(XIFB_CLKREQ), fFwClkreq,
                      rd(0x46430), rd(XIFB_DCPR2), fFwDcpr2, rd(0x44404));
        // display microcontroller: SSP/HTP are 0 when no firmware was loaded; DC_STATE_EN; DC5/DC6 entry counts (display 12)
        o += snprintf(b + o, n - o, " | dmc ssp %08x htp %08x prog0 %08x dc_state_en %08x load %d", rd(0x8f074), rd(0x8f004), rd(0x80000),
                      rd(0x45504), fDmcResult);
        if (isDisplay12() && !isMtl()) o += snprintf(b + o, n - o, " dc5 %u dc6 %u", rd(0x101084), rd(0x101088));
        o += snprintf(b + o, n - o, " | qgv global %08x dclk %u %u %u %u psf %08x request %03x reply %08x tries %d", fQgvGlobal, fQgvDclk[0],
                      fQgvDclk[1], fQgvDclk[2], fQgvDclk[3], fQgvPsf, fQgvReq, fQgvReply, fQgvTries);
        o += snprintf(b + o, n - o, " | psr ctl %08x status %08x perf %u dbg %08x sink v%u caps %02x tps3 %d sync %u err %d", rd(XIFB_PSR_CTL),
                      rd(XIFB_PSR_STATUS), rd(XIFB_PSR_PERF), rd(XIFB_PSR_DBG), fPsrVer, fPsrCaps, fPsrTps3, fPsrSync, fPsrErr);
        o += snprintf(b + o, n - o, " | panel %s capable %d count %u err %d down %u ms up %u ms aux %u ms fixed %u cr %u eq %u lanes %02x %02x align %02x adjust %02x %02x rev %02x refclk %u (%08x, now %08x) dc9 %u err %x (wells %08x dc %08x cdclk %08x dbuf %08x)",
                      fPanelOff ? "OFF" : "on", fPanelOff ? 1 : (int)panelCapable(), fPanelCount, fPanelErr, fPanelDownMs, fPanelUpMs,
                      fPanelAuxMs, fPanelRegFix, fPanelCr, fPanelEq, fPanelSt[0], fPanelSt[1], fPanelSt[2], fPanelAdj[0], fPanelAdj[1], fPnlRev, fRefclkCount, fRefclkRead, rd(XIFB_SCHICKEN1),
                      fDc9Count, fDc9Err, fDc9After[0], fDc9After[1], fDc9After[2], fDc9After[3]);
        o += snprintf(b + o, n - o, " | wells driver %08x (firmware %08x) bios %08x fuse %08x dbuf %08x %08x", rd(XIFB_PWR_DRIVER),
                      fFwWells, rd(0x45400), rd(XIFB_FUSE_STATUS), rd(0x45008), rd(0x44fe8));
        return o;
    }
public:
    static int hdmiProbeCtl(struct sysctl_oid*,void*,int,struct sysctl_req*);
    static int hdmiPrepareProgressCtl(struct sysctl_oid*,void*,int,struct sysctl_req*);
    static int powerCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int powerInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int regCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int auxCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int auxInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int panelTestCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int gMuxBackS;
    static int muxCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int muxInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    static int muxBackCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
private:
    void powerStart();
    // what this driver decided about the panel, readable with ioreg (the kernel log wraps within minutes)
    void note(const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4))) {
        char b[160]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
        setProperty(key, b); XIFBLOG("%s: %s", key, b);
    }
    // Read only: what the firmware left for the package to sleep with the screen on. Without watermarks above level 0
    // the display cannot wait for memory, and the package stays in PC2; i915 programs up to eight levels.
    void powerNote() {
        if (!fR) return;
        note("XeFBPlaneWM", "%08x %08x %08x %08x %08x %08x %08x %08x", rd(0x70240), rd(0x70244), rd(0x70248), rd(0x7024c),
             rd(0x70250), rd(0x70254), rd(0x70258), rd(0x7025c));
        note("XeFBCursorWM", "%08x %08x %08x %08x %08x %08x %08x %08x", rd(0x70140), rd(0x70144), rd(0x70148), rd(0x7014c),
             rd(0x70150), rd(0x70154), rd(0x70158), rd(0x7015c));
        note("XeFBPower", "buf %08x trans %08x line %08x dbuf %08x/%08x dc %08x wells %08x cdclk %08x psr %08x/%08x",
             rd(XIFB_P1_BUF), rd(0x70268), rd(0x45270), rd(0x45008), rd(0x44fe8), rd(0x45504), rd(0x45404), rd(0x46000),
             rd(XIFB_PSR_CTL), rd(XIFB_PSR2_CTL));
    }
    // sleep diagnostic (-xefbsleep): snapshots before going down and on the way up; mach_continuous_time minus
    // mach_absolute_time grows only while the machine sleeps, so the two deltas say whether it really slept
    bool fSleepOn = false; unsigned long fPwrState = 2; uint32_t fSleepDowns = 0, fSleepUps = 0;
    uint32_t fSnapDown[XIFB_SLEEP_N] = {}, fSnapUp[XIFB_SLEEP_N] = {}; unsigned long fSnapDownTo = 0, fSnapUpFrom = 0;
    uint64_t fSlept0 = 0, fSlept1 = 0, fSleptMs = 0; uint32_t fBlSaved[3] = {}, fBlCtlKept = 0, fBlDutyKept = 0; bool fBlDark = false;
    static uint64_t sleptNs() {
        uint64_t d = mach_continuous_time() - mach_absolute_time(), ns; absolutetime_to_nanoseconds(d, &ns); return ns;
    }
    void snap(uint32_t *to, const char *what, unsigned long st) {
        for (unsigned i = 0; i < XIFB_SLEEP_N; i++) to[i] = rd(kXifbSleepRegs[i].off);
        for (unsigned i = 0; i < XIFB_SLEEP_N; i += 6) {
            char b[256]; int o = snprintf(b, sizeof b, "sleep %s (state %lu) %u:", what, st, i);
            for (unsigned j = i; j < i + 6 && j < XIFB_SLEEP_N; j++) o += snprintf(b + o, sizeof b - o, " %s=%08x", kXifbSleepRegs[j].name, to[j]);
            XIFBLOG("%s", b);
        }
        if (OSData *d = OSData::withBytes(to, sizeof fSnapDown)) { setProperty(to == fSnapDown ? "XeFBSleepDown" : "XeFBSleepUp", d); d->release(); }
    }
    // on the way down: record, then dark backlight (period, duty and control saved); on the way up: record first, then
    // give the PWM back only if it was lost. Nothing else is touched: this stage only learns what sleep takes away
    void sleepDown(unsigned long to) {
        fSleepDowns++; fSnapDownTo = to; fSlept0 = sleptNs(); snap(fSnapDown, "down", to);
        // whatever the state: IOGraphics goes 2, 1, 0 on some machines, and only the first step comes here. Not while DC5/DC6 is
        // allowed: powerSet() saved before allowing it, and panelDown() saves again once out of it
        if (!fPanelOff) {
            const bool awake = !(fPower & XIFB_PW_DC);
            fLostSeq = fLostPhy = 0; if (awake) lostSave();
            fBlCtlKept = awake && pwmReg() ? rd(fBlCtl) : 0; fBlDutyKept = blNow();
        }
        if (fBlPeriod && to == 0) {
            fBlSaved[0] = rd(fBlCtl); fBlSaved[1] = rd(fBlCtl + 4); const bool off = fBlAux.kind && fPanelOff;
            const uint32_t was = off ? fPnl.blduty : fBlDark ? fBlSaved[2] : blNow();
            if (!off) blSet(0);
            fBlSaved[2] = was; fBlDark = true;
        }
    }
    void sleepUp(unsigned long from) {
        fSleepUps++; fSnapUpFrom = from; fSlept1 = sleptNs(); snap(fSnapUp, "up", from);
        fSleptMs = fSlept1 > fSlept0 ? (fSlept1 - fSlept0) / 1000000 : 0;
        XIFBLOG("sleep: up from state %lu, slept %llu ms since the way down", from, (unsigned long long)fSleptMs);
        // panelUp() has done this where the panel goes off with the display; this is for the others
        if ((gRestore & 1) && !fPanelOff && pwmReg()) {
            LostIo io = { this }; const uint32_t m = xifbPwmRestore(io, fSeqKept, fBlCtl); lostSeq(m);
            if (m && !fBlDark && (fBlCtlKept & (1u << 31)) && !(rd(fBlCtl) & (1u << 31))) { wr(fBlCtl + 8, fBlDutyKept); wr(fBlCtl, fBlCtlKept); }
        }
        if (fBlDark) {
            fBlDark = false;
            const uint32_t c = rd(fBlCtl);
            if (fBlAux.kind) {                                       // the panel may have lost its power on the way: all of it again
                if (fPowerLock) IOLockLock(fPowerLock);
                if (!fPanelOff) {
                    if (fPower & XIFB_PW_DC) dcSet(0);
                    blAuxOn(fBlSaved[2]);
                    if (fPower & XIFB_PW_DC) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
                }
                if (fPowerLock) IOLockUnlock(fPowerLock);
            } else if (!(c & (1u << 31)) || rd(fBlCtl + 4) != fBlSaved[1]) {
                wr(fBlCtl + 4, fBlSaved[1]); wr(fBlCtl + 8, fBlSaved[2]); wr(fBlCtl, fBlSaved[0]);
                XIFBLOG("sleep: PWM was lost (%08x), written back", c);
            } else wr(fBlCtl + 8, fBlSaved[2]);
        }
    }
public:
    static int sleepInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    int sleepInfo(char *b, size_t n) {
        int o = snprintf(b, n, "sleep %s | state %lu downs %u ups %u | last down to %lu, up from %lu, slept %llu ms\n",
                         fSleepOn ? "allowed (-xefbsleep)" : "forbidden (boot driver default)", fPwrState, fSleepDowns, fSleepUps,
                         fSnapDownTo, fSnapUpFrom, (unsigned long long)fSleptMs);
        o += snprintf(b + o, n - o, "down wait %d ms max | waited %u (timeouts %u, last %u ms, max %u ms), at once %u | wsaa %08x\n",
                      gDownWaitMs, fDownWaits, fDownTimeouts, fDownLastMs, fDownMaxMs, fDownNow, fWsaa);
        o += snprintf(b + o, n - o, "handshake: will-change to %u flags %08x | pwrs %u at %u ms | cena %08x value %u (x%u) enab %08x value %u\n",
                      fDiagWillState, fDiagWillFlags, fDiagPwrs, fDiagPwrsMs, fDiagCena, fDiagCenaV, fDiagCenaN, fDiagEnab, fDiagEnabV);
        o += snprintf(b + o, n - o, "given back since start (xefb_restore %d): power sequencer or PWM %u (last %x), PHY %u (last %03x), cursor %u\n",
                      gRestore, fLostSeqN, fLostSeq, fLostPhyN, fLostPhy, fLostCurN);
        for (unsigned i = 0; i < XIFB_SLEEP_N && o < (int)n - 64; i++)
            o += snprintf(b + o, n - o, "%06x %-20s %08x %08x%s\n", kXifbSleepRegs[i].off, kXifbSleepRegs[i].name, fSnapDown[i],
                          fSnapUp[i], fSnapDown[i] != fSnapUp[i] ? "  *" : "");
        return o;
    }
    // IONDRVFramebuffer::initForPM registers here: without -xefbsleep it is passed on as is
    IOReturn registerPowerDriver(IOService *drv, IOPMPowerState *st, unsigned long n) override {
        int on = 0;
        if (drv == this && st && n && n <= 4 && PE_parse_boot_argn("-xefbsleep", &on, sizeof on)) {
            IOPMPowerState c[4]; bcopy(st, c, n * sizeof c[0]);
            for (unsigned long i = 0; i < n; i++) c[i].capabilityFlags &= ~kIOPMPreventSystemSleep;
            fSleepOn = true; XIFBLOG("sleep: allowed by -xefbsleep (%lu power states, flag dropped)", n);
            return IONDRVFramebuffer::registerPowerDriver(drv, c, n);
        }
        return IONDRVFramebuffer::registerPowerDriver(drv, st, n);
    }
    // IOGraphics hands WillPowerOff to the accelerator's display pipe as soon as the framebuffer leaves state 2, and
    // from then on the pipe refuses every transaction with kIOReturnNoPower (IOAccelDisplayPipe::
    // framebuffer_will_power_off sets the pipe's powered-off flag, IOAccelDisplayPipeUserClient2::transactionEnd checks
    // it). WindowServer blanks the display with such a transaction and only then reports kIOWSAA_Sleep; with the
    // framebuffer gone first its display sleep never completes: no lock screen, and a 30 s PM timeout at system sleep.
    // Going down from 2 therefore waits on a thread call for WindowServer's WSAA sleep, at most xefb_down_wait_ms;
    // PM gets an ack time now and the acknowledgement afterwards.
    static int gDownWaitMs, gScalerFix, gRestore;
    thread_call_t fDownCall = nullptr; unsigned long fDownOrd = 0; IOService *fDownDev = nullptr;
    volatile uint32_t fWsaa = 0; volatile bool fWsAsleep = false;
    uint32_t fDownWaits = 0, fDownTimeouts = 0, fDownLastMs = 0, fDownMaxMs = 0, fDownNow = 0;
    static void downWait(thread_call_param_t me_, thread_call_param_t) {
        XeGfxIntelFramebuffer *me = (XeGfxIntelFramebuffer *)me_;
        const uint64_t t0 = mach_absolute_time();
        uint64_t ns = 0;
        for (;;) {
            absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
            if (me->fWsAsleep || ns >= (uint64_t)gDownWaitMs * 1000000ull) break;
            IOSleep(5);
        }
        const uint32_t ms = (uint32_t)(ns / 1000000);
        const bool ok = me->fWsAsleep;
        me->fDownWaits++; me->fDownLastMs = ms; if (ms > me->fDownMaxMs) me->fDownMaxMs = ms; if (!ok) me->fDownTimeouts++;
        XIFBLOG("power: down to state %lu after %u ms, WindowServer %s (wsaa %08x)", me->fDownOrd, ms,
                ok ? "had blanked the display" : "did not blank it in time", me->fWsaa);
        const IOReturn r = me->powerBody(me->fDownOrd, me->fDownDev);
        if (r == kIOPMAckImplied) me->acknowledgeSetPowerState();
    }
    // diagnostics for the WindowServer sleep handshake (IOFramebuffer sends kIOFBNS_Sleep only for an online display,
    // after powerStateWillChangeTo clears isUsable; it powers the hardware with setAttribute(kIOPowerStateAttribute))
    uint64_t fDiagDownAt = 0; uint32_t fDiagWillFlags = 0, fDiagWillState = 9, fDiagWillMs = 0, fDiagPwrs = 9, fDiagPwrsMs = 0;
    IOReturn fDiagCena = 0, fDiagEnab = 0; uint32_t fDiagCenaV = 0, fDiagEnabV = 0, fDiagCenaN = 0, fDiagConnLogs = 0;
    uint32_t sinceDownMs() {
        if (!fDiagDownAt) return 0;
        uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - fDiagDownAt, &ns); return (uint32_t)(ns / 1000000);
    }
    IOReturn powerStateWillChangeTo(IOPMPowerFlags flags, unsigned long st, IOService *dev) override {
        if (st < 2) fDiagDownAt = mach_absolute_time();
        fDiagWillFlags = (uint32_t)flags; fDiagWillState = (uint32_t)st; fDiagWillMs = 0;
        XIFBLOG("power: will change to %lu, flags %08lx (usable %d)", st, (unsigned long)flags, !!(flags & kIOPMDeviceUsable));
        return IONDRVFramebuffer::powerStateWillChangeTo(flags, st, dev);
    }
    IOReturn setPowerState(unsigned long ord, IOService *dev) override {
        if (ord < 2) XIFBLOG("power: setPowerState %lu, %u ms after will-change", ord, sinceDownMs());
        if (ord < 2 && fPwrState == 2 && fDownCall && gDownWaitMs > 0 && !fWsAsleep && !fMux.offline) {   // offline: WindowServer has nothing to blank
            fDownOrd = ord; fDownDev = dev;
            thread_call_enter(fDownCall);
            return (IOReturn)((gDownWaitMs + 10000) * 1000);           // microseconds
        }
        if (ord < 2 && fPwrState == 2) fDownNow++;
        return powerBody(ord, dev);
    }
    // the level the slider asks for, from the display macOS attached to this framebuffer; 0: not known
    unsigned blAsked() const {
        unsigned n = 0;
        OSIterator *i = getClientIterator(); if (!i) return 0;
        while (OSObject *c = i->getNextObject()) {
            IOService *connect = OSDynamicCast(IOService, c); OSIterator *j = connect ? connect->getClientIterator() : nullptr; if (!j) continue;
            while (OSObject *o = j->getNextObject()) {
                IOService *d = o->metaCast("AppleBacklightDisplay") ? OSDynamicCast(IOService, o) : nullptr; if (!d) continue;
                OSObject *p = d->copyProperty("IODisplayParameters"); if (!p) continue;
                OSDictionary *all = OSDynamicCast(OSDictionary, p), *one = all ? OSDynamicCast(OSDictionary, all->getObject("linear-brightness-probe")) : nullptr;
                if (OSNumber *v = one ? OSDynamicCast(OSNumber, one->getObject("value")) : nullptr) n = v->unsigned32BitValue();
                p->release();
            }
            j->release();
        }
        i->release(); return n;
    }
    void blKeep() {                                                         // xifb_blkeep.h (issue 41)
        IORegistryEntry *o = IORegistryEntry::fromPath("/options", gIODTPlane); if (!o) return;
        OSObject *v = o->copyProperty(XIFB_BL_KEPT); OSData *d = OSDynamicCast(OSData, v);
        const unsigned kept = d && d->getLength() == 2 ? xifbLe((const uint8_t *)d->getBytesNoCopy(), 2) : 0, asked = blAsked(), k = xifbBlKeep(kept, asked, XIFB_BL_MAX);
        if (v) v->release();
        const uint8_t b[2] = { (uint8_t)k, (uint8_t)(k >> 8) };
        if (OSData *n = k ? OSData::withBytes(b, 2) : nullptr) {
            const bool ok = o->setProperty(XIFB_BL_KEPT, n); n->release();
            XIFBLOG("backlight: the level kept for the next start was %u, the slider asks for %u%s", kept, asked, ok ? "" : " (NVRAM refused it)");
        }
        o->release();
    }
    // the next start is the firmware's: it draws on the integrated GPU
    void systemWillShutdown(IOOptionBits spec) override {
        hdmiQuiesce();
        if (fBlPeriod && !fMux.moved) blKeep();                             // on the NVIDIA GPU the slider is the other display's
        if (fMux.moved) { XIFBLOG("mux: back to the integrated GPU before the shutdown"); fMuxAcpi.order(XIFB_MUX_IGPU); }
        IONDRVFramebuffer::systemWillShutdown(spec);
    }
    IOReturn powerBody(unsigned long ord, IOService *dev) {
        if(ord<2&&fPwrState==2)hdmiTransition(true,false); // B before A or PCI D3
        if (fMuxLock) IOLockLock(fMuxLock);
        const bool down = ord < 2 && fPwrState == 2, up = ord == 2 && fPwrState < 2, away = fMux.away();
        if (down) scanoutHold(true, "display sleep");
        if (fSleepOn && fR) {
            if (down) sleepDown(ord);
        }
        // the panel goes down after IOGraphics has stopped with it and comes back before IOGraphics resumes
        if (ord > 0 && fPwrState == 0) xgD3Up(OSDynamicCast(IOPCIDevice, getProvider()), XG_D3_SCREEN);
        if (ord > 0 && fPwrState == 0 && fR && fRefclkSet) refclkSet(false);
        if (up && fR && fPanelOff && !away) panelSet(false);          // the other GPU's panel stays dark on this side
        if (fSleepOn && fR && up) sleepUp(fPwrState);
        if (up && fR && !away) scalerFixWake();
        fPwrState = ord;
        if (up && !away) scanoutHold(false, "");
        // not across this call: it may wait for IOGraphics' own lock, which setDisplayMode()'s caller holds
        if (fMuxLock) IOLockUnlock(fMuxLock);
        const IOReturn r = IONDRVFramebuffer::setPowerState(ord, dev);
        if (fMuxLock) IOLockLock(fMuxLock);
        if (down && fR && (fPower & XIFB_PW_PANEL)) panelSet(true);
        if (ord == 0 && fR && fPanelOff && (fPower & XIFB_PW_REFCLK)) refclkSet(true);
        // nothing here touches the registers from now on: XeGfx may have asked for the PCI function in D3 (xegfxpm=2)
        if (ord == 0 && fDc9On && !fDc9Err && xgD3Down(OSDynamicCast(IOPCIDevice, getProvider()), XG_D3_SCREEN, XG_D3_GPU))
            XIFBLOG("power: the GPU and the display are down, PCI function to D3");
        if (up && away && fPanelOff && (fPower & XIFB_PW_DC) && fPowerLock) {   // panelUp() would have allowed them again
            IOLockLock(fPowerLock); dcSet(fPower & XIFB_PW_DC6 ? 2 : 1); IOLockUnlock(fPowerLock);
        }
        if (fMuxLock) IOLockUnlock(fMuxLock);
        if (up && (away || fPsrLate) && fMuxCall) thread_call_enter(fMuxCall);   // asked back while asleep, the firmware moved the mux, or self refresh still to come
        if(up&&fHdmiProfile&&fPowerLock){
            const auto wake=XeHdmiReview::pmWake(r,kIOPMAckImplied);
            if(wake==XeHdmiReview::ImmediateWake)hdmiTransition(false,false);
            else if(wake==XeHdmiReview::PendingWake){
                IOLockLock(fPowerLock);
                fHdmiPmWakePending=fHdmiPmTransition&&!fHdmiStopping;
                hdmiRefreshPmGateLocked();
                IOLockUnlock(fPowerLock);
            }
        }
        return r;
    }
private:
    OSDictionary *fBlPanels = nullptr;   // kept: AppleIntelPanel drops its table while it still points into it
    void blProfile() {
        if (fBlPanels || fEdidLen < 128) return;
        OSDictionary *m = serviceMatching("AppleIntelPanel"); if (!m) return;
        IOService *p = copyMatchingService(m); m->release();
        if (!p) { note("XeFBBrightness", "no AppleIntelPanel service (PNLF device missing?)"); return; }
        OSDictionary *tab = OSDynamicCast(OSDictionary, p->getProperty("ApplePanels"));
        uint32_t uid = 1;                                        // what AppleIntelPanel::start uses without a _UID
        if (IOService *dev = p->getProvider())
            if (OSString *u = OSDynamicCast(OSString, dev->getProperty("_UID"))) uid = (uint32_t)strtoul(u->getCStringNoCopy(), nullptr, 10);
        char key[32]; snprintf(key, sizeof key, "F%uT%04x", uid, fEdid[10] | fEdid[11] << 8);
        if (!tab) note("XeFBBrightness", "%s: the panel table is already gone", key);
        else if (tab->getObject(key)) note("XeFBBrightness", "%s: listed by AppleBacklight", key);
        else {
            OSDictionary *c = OSDictionary::withDictionary(tab);
            OSData *d = OSData::withBytes(xifbBlCurve, sizeof xifbBlCurve);
            if (c && d && c->setObject(key, d) && p->setProperty("ApplePanels", c)) {
                fBlPanels = c; c->retain();
                note("XeFBBrightness", "%s: generic curve added, %s %u", key, fBlAux.kind ? "over AUX, highest level" : "PWM period", fBlPeriod);
            }
            if (d) d->release();
            if (c) c->release();
        }
        p->release();
    }

    // --- modes (see XIFB_MODE_ID) ---
    struct Size { uint16_t w, h; } fSize[XIFB_MAX_SIZES] = {};
    struct Rate { uint32_t vtot, hz16; } fRate[XIFB_MAX_RATES] = {};
    unsigned fSizes = 0, fRates = 0;             // 0 sizes: only the boot driver's mode
    IODisplayModeID fBase = 0;                   // the boot driver's mode: size 0 at rate 0
    IOPixelInformation fBasePi = {};
    volatile uint32_t fMode = 0;                 // size * 16 + rate on the panel now
    bool fMsaIgnore = false, fAsking = false;
    IOSimpleLock *fModeLock = nullptr;
    // EDID display range limits, only as i915 takes them: EDID 1.4 with continuous frequency, plain range limits
    bool rangeHz(uint32_t *lo, uint32_t *hi) const {
        if (fEdidLen < 128 || fEdid[18] != 1 || fEdid[19] < 4 || !(fEdid[24] & 1)) return false;
        for (int o = 54; o <= 108; o += 18) {
            const uint8_t *d = fEdid + o;
            if (d[0] || d[1] || d[2] || d[3] != 0xfd || d[10] != 1) continue;
            *lo = d[5] + ((d[4] & 3) == 3 ? 255 : 0); *hi = d[6] + ((d[4] & 2) ? 255 : 0);
            return *lo && *hi > *lo;
        }
        return false;
    }
    void modeSetup() {
        int off = 0;
        if (PE_parse_boot_argn("-xeintelfbnomodes", &off, sizeof off)) { note("XeFBModes", "off by boot-arg"); return; }
        if (!fR || !fTimingOk) { note("XeFBModes", "firmware mode only: no detailed timing"); return; }
        const uint32_t W = fT[NVK5_T_HVIS], H = fT[NVK5_T_VVIS], src = ((W - 1) << 16) | (H - 1), pl = ((H - 1) << 16) | (W - 1);
        // the firmware's plain layout: pipe A on this timing, plane 1 linear over the whole panel, no scaler in use
        if (!(rd(XIFB_TRANSCONF) & (1u << 31)) || rd(XIFB_HTOTAL) != (((fT[NVK5_T_HTOT] - 1) << 16) | (W - 1)) ||
            rd(XIFB_VTOTAL) != (((fT[NVK5_T_VTOT] - 1) << 16) | (H - 1)) || rd(XIFB_PIPESRC) != src || rd(XIFB_P1_SIZE) != pl ||
            !(rd(XIFB_P1_CTL) & (1u << 31)) || (rd(XIFB_P1_CTL) & (7u << 10)) || rd(XIFB_P1_OFFSET) ||
            (rd(XIFB_PS_CTRL) & (1u << 31)) || (rd(XIFB_PS2_CTRL) & (1u << 31))) {
            note("XeFBModes", "firmware mode only: h %08x v %08x src %08x plane %08x/%08x/%08x ps %08x/%08x", rd(XIFB_HTOTAL), rd(XIFB_VTOTAL),
                 rd(XIFB_PIPESRC), rd(XIFB_P1_CTL), rd(XIFB_P1_SIZE), rd(XIFB_P1_OFFSET), rd(XIFB_PS_CTRL), rd(XIFB_PS2_CTRL));
            return;
        }
        fModeLock = IOSimpleLockAlloc(); if (!fModeLock) return;
        fRate[0].vtot = fT[NVK5_T_VTOT]; fRate[0].hz16 = fHz16; fRates = 1;
        uint32_t lo = 0, hi = 0; uint8_t cap = 0;
        const bool range = rangeHz(&lo, &hi), dpcd = xifbDpcd(0x007, &cap, false);
        fMsaIgnore = dpcd && (cap & 0x40);
        // self refresh and variable refresh own the vertical total when the firmware left them on
        const bool busy = ((rd(XIFB_VRR_CTL) | rd(XIFB_PSR_CTL) | rd(XIFB_PSR2_CTL)) & (1u << 31)) != 0;
        static const uint16_t rates[] = { 90, 60, 48 };
        for (unsigned i = 0; range && !busy && !fExt.branch && i < sizeof rates / sizeof rates[0] && fRates < XIFB_MAX_RATES; i++) {
            const uint32_t line = fT[NVK5_T_HTOT] * rates[i];
            const uint32_t vt = (uint32_t)(((uint64_t)fT[NVK5_T_PCLK] + line / 2) / line);
            if (rates[i] < lo || rates[i] > hi || vt > 8192 || vt < fRate[0].vtot + fRate[0].vtot / 20) continue;
            fRate[fRates].vtot = vt;
            fRate[fRates++].hz16 = (uint32_t)(((uint64_t)fT[NVK5_T_PCLK] << 16) / ((uint64_t)fT[NVK5_T_HTOT] * vt));
        }
        fSize[0].w = (uint16_t)W; fSize[0].h = (uint16_t)H; fSizes = 1;
        static const uint16_t widths[] = { 3200, 2880, 2560, 2048, 1920, 1680, 1600, 1440, 1280, 1024 };
        for (unsigned i = 0; i < sizeof widths / sizeof widths[0] && fSizes < 5; i++) {
            const uint32_t w = widths[i], h = w * H / W;
            if (w >= W || w * H % W || (h & 1) || h < 576) continue;   // the panel's exact shape, even lines
            fSize[fSizes].w = (uint16_t)w; fSize[fSizes++].h = (uint16_t)h;
        }
        note("XeFBModes", "%u sizes, %u rates; EDID range %u-%u Hz, DPCD 007 %s%02x%s", fSizes, fRates, lo, hi, dpcd ? "" : "unread ", cap,
             busy ? ", VRR or PSR left on by the firmware" : "");
    }
    // the GOP's surface as the CPU writes it, for scanoutHold(); nothing depends on it
    IOMemoryMap *fGopMap = nullptr;
    void gopMap() {
        if (fGopMap) return;
        IODeviceMemory *mem = IONDRVFramebuffer::getApertureRange(kIOFBSystemAperture);
        if (!mem) return;
        if (mem->getLength() >= (uint64_t)fBasePi.bytesPerRow * fBasePi.activeHeight) fGopMap = mem->map(kIOMapWriteCombineCache);
        mem->release();
    }
    // the boot driver's answers, kept: later calls come from any thread and must not enter it
    bool modesOn() {
        if (fSizes && !fBase && !fAsking) {
            fAsking = true;                      // the boot driver's methods may call back into ours
            IODisplayModeID m = 0; IOIndex d = 0; IOPixelInformation pi; bzero(&pi, sizeof pi);
            if (IONDRVFramebuffer::getCurrentDisplayMode(&m, &d) == kIOReturnSuccess && m > 0 && (uint32_t)m < XIFB_MODE_ID &&
                IONDRVFramebuffer::getPixelInformation(m, d, kIOFBSystemAperture, &pi) == kIOReturnSuccess) {
                if (pi.activeWidth == fSize[0].w && pi.activeHeight == fSize[0].h && pi.bytesPerRow >= pi.activeWidth * 4 &&
                    pi.bitsPerPixel == 32 && (rd(XIFB_P1_STRIDE) & 0x7ffu) * 64 == pi.bytesPerRow) { fBasePi = pi; gopMap(); hidpiAdopt(); fBase = m; if (fBig) bigShow(); }   // shown at once: without an accelerator nobody asks again
                else { fSizes = 0; note("XeFBModes", "firmware mode only: boot driver says %ux%u pitch %u", pi.activeWidth, pi.activeHeight, pi.bytesPerRow); }
            }
            fAsking = false;
        }
        return fSizes && fBase;
    }
    bool modeOf(IODisplayModeID id, uint32_t *m) {
        if (!modesOn()) return false;
        if (id == fBase) { *m = 0; return true; }
        const uint32_t v = (uint32_t)id - XIFB_MODE_ID;
        if (id <= XIFB_MODE_ID || (v >> 4) >= fSizes || (v & 15) >= fRates) return false;
        *m = v; return true;
    }
    IODisplayModeID idOf(uint32_t m) const { return m ? (IODisplayModeID)(XIFB_MODE_ID + m) : fBase; }
    bool framesRun() { const uint32_t a = rd(0x70040); for (int i = 0; i < 120; i++) { if (rd(0x70040) - a >= 2) return true; IODelay(500); } return false; }
    // see XIFB_FIX_*: the firmware's values are kept the first time and come back when the scaler goes off
    uint32_t fFixOld[3] = {}; int fFixed = 0;
    // display 13 and 14 must never try to recover by themselves when the pipe runs out of data (i915 icl_set_pipe_chicken): what
    // was a flicker becomes a torn picture. Not only with the scaler, as it was here (issue 50: 1600x900 good, 1920x1080 torn)
    void recoveryOff(const char *when) {
        if (!(isDisplay13() || isMtl()) || !(gScalerFix & XIFB_FIX_RECOVERY)) return;
        const uint32_t c = rd(XIFB_CHICKEN);
        if (c & (1u << 30)) return;
        wr(XIFB_CHICKEN, c | (1u << 30)); XIFBLOG("the pipe's own recovery is off %s (%08x)", when, rd(XIFB_CHICKEN));
    }
    void scalerFix(bool scaled) {
        const int v = scaled && isDisplay13() ? gScalerFix : 0;
        if (!v && !fFixed) return;
        if (!fFixed) { fFixOld[0] = rd(XIFB_CHICKEN); fFixOld[1] = rd(XIFB_PIPE_ARB); fFixOld[2] = rd(XIFB_P1_CTL) & (7u << 28); }
        wr(XIFB_CHICKEN, fFixOld[0] | (v & XIFB_FIX_RECOVERY ? 1u << 30 : 0));
        wr(XIFB_PIPE_ARB, fFixOld[1] | (v & XIFB_FIX_PIPE_ARB ? 1u << 13 : 0));
        wr(XIFB_P1_CTL, (rd(XIFB_P1_CTL) & ~(7u << 28)) | (v & XIFB_FIX_SLOTS ? 1u << 28 : fFixOld[2]));   // armed by PLANE_SURF
        fFixed = v;
    }
    // back from display sleep in a smaller size: nothing sets the mode again, and the pipe may have lost the two settings
    void scalerFixWake() {
        recoveryOff("again after waking");
        if (!fFixed) return;
        const uint32_t c = rd(XIFB_CHICKEN), a = rd(XIFB_PIPE_ARB);
        const uint32_t cw = c | (fFixed & XIFB_FIX_RECOVERY ? 1u << 30 : 0), aw = a | (fFixed & XIFB_FIX_PIPE_ARB ? 1u << 13 : 0);
        if (cw != c) wr(XIFB_CHICKEN, cw);
        if (aw != a) wr(XIFB_PIPE_ARB, aw);
        XIFBLOG("scaler fix %d after waking: recovery %08x arb %08x, %s", fFixed, c, a, cw != c || aw != a ? "written again" : "kept");
    }
    // everything here latches at the next vertical blank, so it is written well before one, without interruption
    void modeProgram(uint32_t m) {
        const uint32_t W = fSize[0].w, H = fSize[0].h, w = fSize[m >> 4].w, h = fSize[m >> 4].h, vt = fRate[m & 15].vtot;
        for (int i = 0; i < 6000; i++) { const uint32_t l = rd(XIFB_SCANLINE) & 0xfffffu; if (l > 8 && l < H / 2) break; IODelay(5); }
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fModeLock);
        wr(XIFB_PIPESRC, ((w - 1) << 16) | (h - 1));
        wr(XIFB_PS_CTRL, w == W ? 0 : 1u << 31);                  // pipe binding, normal mode, medium filter
        if (w != W) { wr(XIFB_PS_VPHASE, xifbPhase(h, H)); wr(XIFB_PS_HPHASE, xifbPhase(w, W)); }
        wr(XIFB_PS_POS, 0);
        wr(XIFB_PS_SIZE, w == W ? 0 : (W << 16) | H);             // arms the scaler
        wr(XIFB_P1_SIZE, ((h - 1) << 16) | (w - 1));
        scalerFix(w != W);
        wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));                       // arms the plane
        wr(XIFB_VBLANK, (rd(XIFB_VBLANK) & 0xffffu) | ((vt - 1) << 16));
        wr(XIFB_VTOTAL, ((vt - 1) << 16) | (H - 1));
        IOSimpleLockUnlockEnableInterrupt(fModeLock, is);
    }
    // what the pipe must hold after modeProgram(); one HiDPI switch showed the picture unscaled with a clean log (2026-12-21)
    bool scalerOk(uint32_t m) {
        const uint32_t W = fSize[0].w, H = fSize[0].h, w = fSize[m >> 4].w, h = fSize[m >> 4].h; const bool s = w != W;
        return rd(XIFB_PIPESRC) == (((w - 1) << 16) | (h - 1)) && rd(XIFB_P1_SIZE) == (((h - 1) << 16) | (w - 1)) &&
               (rd(XIFB_PS_CTRL) >> 31) == (s ? 1u : 0u) && rd(XIFB_PS_POS) == 0 && rd(XIFB_PS_SIZE) == (s ? (W << 16) | H : 0u);
    }
    void scalerNote(const char *when, uint32_t m) {
        note("XeFBScaler", "%s %ux%u: %s (source %08x plane %08x scaler %08x at %08x size %08x)", when, fSize[m >> 4].w, fSize[m >> 4].h,
             scalerOk(m) ? "ok" : "WRONG", rd(XIFB_PIPESRC), rd(XIFB_P1_SIZE), rd(XIFB_PS_CTRL), rd(XIFB_PS_POS), rd(XIFB_PS_SIZE));
        // did the pipe run out of data in this size: the sticky bit is cleared, then read after a few frames
        wr(XIFB_PIPE_STATUS, 1u << 31); (void)rd(XIFB_PIPE_STATUS);
        for (int i = 0; i < 6; i++) waitFrame();
        const uint32_t st = rd(XIFB_PIPE_STATUS);
        note("XeFBUnderrun", "%ux%u: %s in 6 frames (status %08x recovery %08x arb %08x plane %08x fix %d)", fSize[m >> 4].w, fSize[m >> 4].h,
             st >> 31 ? "OUT OF DATA" : "none", st, rd(XIFB_CHICKEN), rd(XIFB_PIPE_ARB), rd(XIFB_P1_CTL), fFixed);
    }
    IOReturn modeSet(uint32_t m) {
        if(fHdmiProfile&&m!=0)return kIOReturnUnsupportedMode;
        const uint32_t old = fMode;
        if (m == old) return kIOReturnSuccess;
        if (fBig && !bigShow()) return kIOReturnNotReady;
        scanoutHold(true, "a mode change");
        // the clock goes up before the larger picture and down after it, with the panel off
        if (fBig && cdNeed(m) > fCdKhz && !cdSet(cdNeed(m))) { scanoutHold(false, ""); return kIOReturnIOError; }
        // i915 takes PSR and the DC states down around any timing change
        if (fPowerLock) IOLockLock(fPowerLock);
        const uint32_t pw = fPower;
        if (pw & XIFB_PW_DC) dcSet(0);
        if (pw & XIFB_PW_PSR) psrDisable();
        if (fMsaIgnore && (m & 15)) {                             // the sink follows the frames, not the announced timing
            uint8_t v = 0;
            if (xifbDpcd(0x107, &v, false) && !(v & 0x80)) { v |= 0x80; xifbDpcd(0x107, &v, true); }
        }
        // more buffering before a wider picture, less only after it is gone
        const bool wide = fSize[m >> 4].w > fSize[old >> 4].w;
        if (fBig && wide) { curDdb(); wmFor(m); }                     // the cursor's share first: the levels count on it
        modeProgram(m);
        bool ok = framesRun();
        if (ok && !scalerOk(m)) { scalerNote("not taken, again:", m); modeProgram(m); ok = framesRun() && scalerOk(m); }
        if (!ok) modeProgram(old);
        if (fBig && (ok ? !wide : wide)) { waitFrame(); waitFrame(); wmFor(ok ? m : old); }
        if (!fPsrLate) psrAllow();
        if (fPowerLock) IOLockUnlock(fPowerLock);
        if (fBig && cdNeed(ok ? m : old) < fCdKhz) cdSet(cdNeed(ok ? m : old));   // not going down costs only power
        if (!ok) { scanoutHold(false, ""); note("XeFBMode", "mode %x stopped the pipe, back to %x", m, old); return kIOReturnIOError; }
        fMode = m;
        scanoutHold(false, "");
        waitFrame(); scalerNote("after", m);                       // PSR and the DC states are back on by now
        uint32_t t[NVK5_TIMING_WORDS]; bcopy(fT, t, sizeof t);
        t[NVK5_T_VTOT] = fRate[m & 15].vtot; t[NVK5_T_REFRESH_MHZ] = (uint32_t)(((uint64_t)fRate[m & 15].hz16 * 1000) >> 16);
        const uint32_t src[2] = { fSize[m >> 4].w, fSize[m >> 4].h };   // the picture before the scaler: XeGfxAGDC tells WindowServer
        if (OSData *rec = OSData::withBytes(src, sizeof src)) { setProperty("XeFBSource", rec); rec->release(); }
        if (OSData *rec = OSData::withBytes(t, sizeof t)) { setProperty("NVRMTiming", rec); rec->release(); }
        note("XeFBMode", "%ux%u, %u lines, %u.%02u Hz", fSize[m >> 4].w, fSize[m >> 4].h, fRate[m & 15].vtot, fRate[m & 15].hz16 >> 16,
             ((fRate[m & 15].hz16 & 0xffff) * 100) >> 16);
        deskSay();
        return kIOReturnSuccess;
    }
    // --- larger desktops (xeintelfbhidpi=1) ---
    // One block of memory, large enough for the largest and with its pitch, takes the place of the firmware's framebuffer
    // for every size: IOGraphics and XeGfxAccel ask for it like for the firmware's, and the plane moves to it once
    // XeGfx can map it in the GGTT (or, where XeGfx does not run, once WindowServer is up: the GGTT is then nobody's).
    IOBufferMemoryDescriptor *fBig = nullptr; IODeviceMemory *fBigDev = nullptr; uint32_t fBigPitch = 0, fBigOff = 0; bool fBigUp = false, fBigOwn = false;
    uint32_t fCdKhz = 0, fCdBase = 0, fCdRef = 0; int fCdErr = 0;
    uint32_t cdNeed(uint32_t m) const {
        const uint32_t w = fSize[m >> 4].w, h = fSize[m >> 4].h;
        if (w <= fSize[0].w) return fCdBase;
        const XifbCdclk c = xifbCdclkFor(fCdRef, (xifbPixelRate(fT[NVK5_T_PCLK] / 1000, w, h, fSize[0].w, fSize[0].h) + 1) / 2);
        return c.khz > fCdBase ? c.khz : fCdBase;
    }
    // levels for a size of the desktop, against the shares curDdb() fixed: 0 for one that does not even get level 0
    unsigned wmLevels(uint32_t w, uint32_t h, uint32_t *p, uint32_t *c) const {
        const uint32_t khz = xifbPixelRate(fT[NVK5_T_PCLK] / 1000, w, h, fSize[0].w, fSize[0].h), ht = fT[NVK5_T_HTOT];
        const uint32_t room = (fDdbLast & 0xfffu) + 1u - fDdbStart - fCurBlocks;
        unsigned n = 0;
        for (; n < fWmLevels; n++) {
            const uint32_t lat = n ? fLat[n] : fLat[0] + fSagvUs;     // the memory may change speed at level 0
            const XifbWm a = xifbWmLevel(w, ht, khz, lat, 31), b = xifbWmLevel(XIFB_CUR_DIM, ht, khz, lat, 31);
            if (!a.need || !b.need || a.need > room || b.need > fCurBlocks) break;
            p[n] = xifbWmReg(a); c[n] = xifbWmReg(b);
        }
        return n;
    }
    uint32_t fWm0P = 0, fWm0C = 0, fWm0CWas = 0;     // level 0 of a larger desktop; 0: the firmware's and the cursor's own
    uint32_t fWmPBase[XIFB_WM_LEVELS] = {}, fWmCBase[XIFB_WM_LEVELS] = {}; unsigned fWmTopBase = 0;
    void wmFor(uint32_t m) {
        const uint32_t w = fSize[m >> 4].w, h = fSize[m >> 4].h;
        const bool big = w > fSize[0].w;
        if (!big && !fWm0P) return;                                   // nothing of ours is in the registers
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        if (big) {
            if (!fWm0P) { fWm0CWas = rd(XIFB_CUR_WM0); fWmTopBase = fWmTop; bcopy(fWmP, fWmPBase, sizeof fWmP); bcopy(fWmC, fWmCBase, sizeof fWmC); }
            uint32_t p[XIFB_WM_LEVELS] = {}, c[XIFB_WM_LEVELS] = {};
            const unsigned n = wmLevels(w, h, p, c);                   // offered only with level 0 at least
            bcopy(p, fWmP, sizeof p); bcopy(c, fWmC, sizeof c); fWmTop = n ? n - 1 : 0; fWm0P = p[0]; fWm0C = c[0];
        } else {
            bcopy(fWmPBase, fWmP, sizeof fWmP); bcopy(fWmCBase, fWmC, sizeof fWmC); fWmTop = fWmTopBase; fWm0P = 0; fWm0C = 0;
        }
        wr(XIFB_CUR_WM0, big ? fWm0C : fWm0CWas); wr(XIFB_P1_WM0, big ? fWm0P : fWmFw[0]);
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        wmWrite(fPower);                                              // the other levels, and arms both planes
    }
    // The display clock, with the panel, its transcoder and the DC states off (i915 bxt_set_cdclk without crawl): the
    // power controller is told first and given the voltage level last. False, and the old clock, when it does not answer.
    bool cdSet(uint32_t khz) {
        if (khz == fCdKhz || !fPowerLock) return khz == fCdKhz;
        const XifbCdclk t = khz == fCdBase ? XifbCdclk { khz, khz * 2 / fCdRef, khz <= 312000 ? 0u : khz <= 326400 ? 1u : khz <= 556800 ? 2u : 3u }
                                           : xifbCdclkFor(fCdRef, khz);
        if (!t.ratio || t.khz != khz) return false;
        const uint32_t was = fCdKhz, wasRatio = rd(0x46070) & 0xffu, wasCtl = rd(0x46000); fCdErr = 0;
        IOLockLock(fPowerLock);
        const bool alreadyOff = fPanelOff;
        if (!alreadyOff && !panelDown()) { fCdErr = 1; IOLockUnlock(fPowerLock); return false; }
        if (fPower & XIFB_PW_DC) dcSet(0);
        bool ready = false;
        for (int i = 0; i < 50 && !ready; i++) { uint32_t v = 3; ready = xifbPcodeRead(0x7, &v) && (v & 1); if (!ready) IOSleep(1); }
        if (!ready) fCdErr = 2;
        else {
            if (!cdPll(t.ratio)) { fCdErr = 3; cdPll(wasRatio); }
            else { wr(0x46000, (wasCtl & ~0x7ffu) | xifbCdclkDecimal(khz)); fCdKhz = khz; }
            uint32_t lv = fCdErr ? (was <= 312000 ? 0u : was <= 326400 ? 1u : was <= 556800 ? 2u : 3u) : t.level;
            bool told = false;
            for (int i = 0; i < 50 && !told; i++) { uint32_t v = lv; told = xifbPcodeRead(0x7, &v); if (!told) IOSleep(1); }
            if (!told && !fCdErr) fCdErr = 4;                         // the clock did change; only the voltage request failed
        }
        // a higher clock at the old voltage is not kept
        if (fCdErr == 4 && khz > was) { if (cdPll(wasRatio)) { wr(0x46000, wasCtl); fCdKhz = was; } }
        if ((fPower & XIFB_PW_DC) && alreadyOff) dcSet(fPower & XIFB_PW_DC6 ? 2 : 1);
        if (!alreadyOff) panelUp();
        IOLockUnlock(fPowerLock);
        note("XeFBClock", "%u -> %u kHz, now %u, error %d (pll %08x ctl %08x)", was, khz, fCdKhz, fCdErr, rd(0x46070), rd(0x46000));
        return fCdKhz == khz;
    }
    bool cdPll(uint32_t ratio) {
        wr(0x46070, rd(0x46070) & ~(1u << 31));
        if (!waitReg(0x46070, 1u << 30, 0, 2)) return false;
        wr(0x46070, ratio); wr(0x46070, ratio | (1u << 31));
        return waitReg(0x46070, 1u << 30, 1u << 30, 2);
    }
    // in start(), after wmSetup()
    static bool gHidpiNative;      // xeintelfbhidpi=3 leaves the panel's size as the native one, as before
    void hidpiSetup() {
        uint32_t on = 0;
        if (!PE_parse_boot_argn("xeintelfbhidpi", &on, sizeof on) || !on || !fSizes) return;
        gHidpiNative = !(on & 2);
        const uint32_t pll = rd(0x46070), ctl = rd(0x46000), W = fSize[0].w, H = fSize[0].h;
        fCdRef = xifbCdclkRef(rd(0x51004)); fCdBase = fCdKhz = fCdRef * (pll & 0xffu) / 2;
        if (!isDisplay12() || (fDevice & 0xff00) == 0x4c00 || !fWmTop || !fCurReady || !panelCapable()) { note("XeFBHiDPI", "off: display not supported"); return; }
        if (!fCdRef || (pll >> 30) != 3 || (ctl & (3u << 22)) || (ctl & 0x7ffu) != xifbCdclkDecimal(fCdBase)) {
            note("XeFBHiDPI", "off: display clock not as expected (%08x %08x %08x)", pll, ctl, rd(0x51004)); return;
        }
        static const uint8_t twelfths[] = { 24, 21, 20, 18, 16 };      // of the panel: 2, 1.75, 1.67, 1.5 and 1.33 times
        unsigned n = fSizes; uint32_t mw = 0, mh = 0;
        for (unsigned i = 0; i < sizeof twelfths && n < XIFB_MAX_SIZES; i++) {
            const uint32_t w = W * twelfths[i] / 12, h = H * twelfths[i] / 12;
            uint32_t p[XIFB_WM_LEVELS], c[XIFB_WM_LEVELS];
            if (W * twelfths[i] % 12 || H * twelfths[i] % 12 || (w & 15) || (h & 1) || w > 5120 || h > 4096) continue;
            const uint32_t rate = xifbPixelRate(fT[NVK5_T_PCLK] / 1000, w, h, W, H);
            if (!xifbCdclkFor(fCdRef, (rate + 1) / 2).ratio || !wmLevels(w, h, p, c)) continue;
            fSize[n].w = (uint16_t)w; fSize[n++].h = (uint16_t)h;
            if (w > mw) { mw = w; mh = h; }
        }
        if (n == fSizes) { note("XeFBHiDPI", "off: no larger size fits this display"); return; }
        const uint64_t bytes = ((uint64_t)mw * 4 * mh + 0x3fff) & ~0x3fffull;
        fBig = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMapWriteCombineCache,
                                                                bytes, 0x7ffffff000ull);
        IOByteCount len = 0; const addr64_t pa = fBig && fBig->prepare() == kIOReturnSuccess ? fBig->getPhysicalSegment(0, &len, kIOMemoryMapperNone) : 0;
        if (pa && !(pa & 0xfff) && len >= bytes) fBigDev = IODeviceMemory::withRange(pa, bytes);
        if (!fBigDev) { if (fBig) fBig->release(); fBig = nullptr; note("XeFBHiDPI", "off: no %llu MB in one piece", (unsigned long long)(bytes >> 20)); return; }
        fBigPitch = mw * 4;
        note("XeFBHiDPI", "%u larger sizes up to %ux%u, %llu MB, clock now %u kHz", n - fSizes, mw, mh, (unsigned long long)(bytes >> 20), fCdBase);
        fSizes = n;
    }
    // modesOn(): from here on our memory is the framebuffer everybody is told about; the picture so far goes with it
    void hidpiAdopt() {
        if (!fBig) return;
        IOMemoryMap *to = fBigDev->map(kIOMapWriteCombineCache);
        if (!to) { hidpiDrop(); return; }
        bzero((void *)to->getVirtualAddress(), to->getLength());
        // The boot driver may not know its aperture yet (it asks for a current mode that IOGraphics sets after this):
        // the picture is then black until the first frame
        const bool logo = fGopMap != nullptr;
        for (uint32_t y = 0; logo && y < fBasePi.activeHeight; y++)
            bcopy((void *)(fGopMap->getVirtualAddress() + (uint64_t)y * fBasePi.bytesPerRow), (void *)(to->getVirtualAddress() + (uint64_t)y * fBigPitch), fBasePi.activeWidth * 4);
        __asm__ __volatile__("sfence" ::: "memory");
        if (fGopMap) fGopMap->release();
        fGopMap = to; fBasePi.bytesPerRow = fBigPitch;
        XIFBLOG("hidpi: new framebuffer adopted, pitch %u%s", fBigPitch, logo ? "" : ", without the boot picture");
    }
    void hidpiDrop() {
        unsigned n = 0; while (n < fSizes && fSize[n].w <= fSize[0].w) n++;
        fSizes = n; if (fBigDev) fBigDev->release(); fBigDev = nullptr;
        if (fBig) { fBig->complete(); fBig->release(); } fBig = nullptr;
        note("XeFBHiDPI", "off: the new framebuffer could not be mapped");
    }
    // the plane on our memory instead of the firmware's (thread context)
    bool bigShow() {
        if (!fBig || !modesOn() || !fBig) return false;
        if (fBigUp && !fBigOwn) return true;
        const unsigned n = (unsigned)(fBig->getLength() >> 12);
        uint64_t *pg = (uint64_t *)IOMalloc((size_t)n * 8); if (!pg) return false;
        for (unsigned i = 0; i < n; i++) { IOByteCount len = 0; pg[i] = fBig->getPhysicalSegment((IOByteCount)i << 12, &len, kIOMemoryMapperNone); }
        struct { unsigned long long off; int err; } o = { 0, 19 };
        IOService *xe = nullptr; const OSSymbol *fn = OSSymbol::withCStringNoCopy("xgScanoutMap");
        if (OSDictionary *d = serviceMatching("XeGfxResident")) { xe = copyMatchingService(d); d->release(); }
        const bool asked = xe && fn && xe->callPlatformFunction(fn, false, pg, (void *)(uintptr_t)n, (void *)(uintptr_t)0xff, &o) == kIOReturnSuccess;
        if (fn) fn->release();
        if (xe) xe->release();
        const bool got = asked && !o.err; uint64_t off = got ? o.off : 0;
        const bool own = !got && (!asked || o.err == 19 || o.err == -19);
        if (own && fBigOwn) { IOFree(pg, (size_t)n * 8); return true; }
        if (own) {                                                     // no i915 running: the GGTT is only the firmware's.
            off = 0xc0000000u;                                         // If it comes up later, the next call maps it there
            volatile uint64_t *g = (volatile uint64_t *)((volatile uint8_t *)fR + XIFB_GSM) + (off >> 12);
            for (unsigned i = 0; i < n; i++) g[i] = pg[i] | 1;
            wr(0x101008, 1); (void)rd(0x101008);
        }
        IOFree(pg, (size_t)n * 8);
        IOLock *l = flipLock();
        if (!(got || own) || (off & 0x3ffff) || off + fBig->getLength() > XIFB_CUR_GGTT || !l) { note("XeFBHiDPI", "memory not mapped: %d at %llx", o.err, (unsigned long long)off); return false; }
        IOLockLock(l);
        if (!fFlipped) { fGopSurf = rd(XIFB_P1_SURF); fGopStride = rd(XIFB_P1_STRIDE); }
        fGopSurf = (uint32_t)off | (fGopSurf & 0xfffu); fGopStride = (fGopStride & ~0x7ffu) | fBigPitch / 64;
        if (!fFlipped) { wr(XIFB_P1_STRIDE, fGopStride); wr(XIFB_P1_SURF, fGopSurf); fArmedSurf = fGopSurf; }
        fBigOff = (uint32_t)off; fBigOwn = own; fBigUp = true;
        IOLockUnlock(l);
        XIFBLOG("hidpi: framebuffer of %u MB at GGTT %08x%s", n >> 8, fBigOff, asked && !o.err ? "" : " (no i915)");
        return true;
    }
    // levels 1-65535 spread over what the panel can show, from the firmware's minimum up; 0 is off (i915's scale())
    uint32_t blDuty(uint64_t level) const {
        if (!level) return 0;
        return fBlMin + (uint32_t)((level > XIFB_BL_MAX ? XIFB_BL_MAX : level) * (fBlPeriod - fBlMin) / XIFB_BL_MAX);
    }
    uint32_t blLevel(uint32_t duty) const {
        if (!duty) return 0;
        if (duty > fBlPeriod) duty = fBlPeriod;
        const uint32_t l = duty <= fBlMin ? 1 : (uint32_t)((uint64_t)(duty - fBlMin) * XIFB_BL_MAX / (fBlPeriod - fBlMin));
        return l ? l : 1;
    }
    static bool physCopy(uint64_t pa, uint8_t *to, uint32_t n) {
        IODeviceMemory *m = IODeviceMemory::withRange(pa, n); if (!m) return false;
        IOMemoryMap *map = m->map(kIOMapReadOnly); m->release(); if (!map) return false;
        volatile const uint8_t *s = (volatile const uint8_t *)map->getVirtualAddress();
        for (uint32_t i = 0; i < n; i++) to[i] = s[i];
        map->release(); return true;
    }
    // the VBT in the firmware's OpRegion: at its raw VBT address when it gives one, else in mailbox 4 (intel_opregion_setup)
    // auxWait: xifbVbtAuxWait() of the same table
    int vbtMinBrightness(IOPCIDevice *pci, uint32_t *auxWait = nullptr) {
        const uint32_t asls = pci ? pci->configRead32(0xfc) : 0;
        if (!asls || asls == ~0u || (asls & 0xfff)) return -1;
        const uint32_t rs = 8192; int min = -1;
        uint8_t *r = (uint8_t *)IOMalloc(rs); if (!r) return -1;
        if (physCopy(asls, r, rs) && !memcmp(r, "IntelGraphicsMem", 16)) {
            const uint32_t major = r[0x17], minor = r[0x16], n = xifbLe(r + 0x3c2, 4);
            uint64_t pa = (uint64_t)xifbLe(r + 0x3be, 4) << 32 | xifbLe(r + 0x3ba, 4);
            if (major >= 2 && (xifbLe(r + 0x58, 4) & 4) && pa && n >= 64 && n <= (1u << 20)) {
                if (major > 2 || minor >= 1) pa += asls;             // 2.0 gives a physical address, later ones an offset
                if (uint8_t *v = (uint8_t *)IOMalloc(n)) { if (physCopy(pa, v, n)) { min = xifbVbtMinBrightness(v, n); if (auxWait) *auxWait = xifbVbtAuxWait(v, n); } IOFree(v, n); }
            } else if (auxWait) *auxWait = xifbVbtAuxWait(r + 0x400, 0x1800);
            if (min < 0) min = xifbVbtMinBrightness(r + 0x400, 0x1800);
        }
        IOFree(r, rs);
        return min;
    }
    // with xeintelfbaux; +2: turned on as 0.3.0 did, without the wait and the check; +4: 0x344 bit 7 always out
    bool blSetupAux(IOPCIDevice *pci, int aux) {
        BlAux a; uint32_t w = 30; vbtMinBrightness(pci, &w); fBlAux.wait = w < 30 ? 30 : w > 500 ? 500 : w; auxFlags((uint32_t)aux);
        if (!fEdidLen || !fBlAux.probe(a, fEdid, fEdidLen)) return false;
        uint32_t min = 0;
        if (PE_parse_boot_argn("xeintelfbblmin", &min, sizeof min) && min <= 64) fBlAux.min = min * fBlAux.max / 255;
        // a running PWM is what set the level so far
        const uint32_t ctl = rd(XIFB_BL_CTL), period = rd(XIFB_BL_CTL + 4), duty = rd(XIFB_BL_CTL + 8); const bool pwm = ctl != ~0u && (ctl >> 31) && period && period != ~0u;
        if (pwm && duty <= period) { fBlAux.level = (uint32_t)((uint64_t)duty * fBlAux.max / period); if (fBlAux.level < fBlAux.min) fBlAux.level = fBlAux.min; }
        fBlPeriod = fBlAux.max; fBlMin = fBlAux.min;
        const bool ok = blAuxOn(fBlAux.level);
        note("XeFBBrightness", "%s over AUX%s%s: %u to %u, now %u (caps %02x %02x %02x %02x, VESA %02x %02x %02x, EDID %u nits); waiting for AppleBacklight (PNLF device)",
             fBlAux.kind == XifbAuxBl::NITS ? "Intel nits" : "VESA level", ok ? "" : ", the panel refused some of it", pwm ? ", in place of the PWM" : "", fBlMin, fBlPeriod, fBlAux.level,
             fBlAux.caps[0], fBlAux.caps[1], fBlAux.caps[2], fBlAux.caps[3], fBlAux.vesa[0], fBlAux.vesa[1], fBlAux.vesa[2], fBlAux.edid);
        return true;
    }
    // every generation this kext matches has this PWM (i915: cnp_pwm_funcs from Cannon Point on). What decides is what the
    // firmware left running, not the model: no PWM running means a panel dimmed another way, or no panel
    void blSetup(IOPCIDevice *pci) {
        int off = 0;
        if (PE_parse_boot_argn("-xeintelfbnobl", &off, sizeof off)) { note("XeFBBrightness", "off by boot-arg"); return; }
        if (!fR) return;
        int aux = 0; PE_parse_boot_argn("xeintelfbaux", &aux, sizeof aux);
        // +8: over AUX even though the firmware left a PWM running, for a panel that stops listening to it (issue 43)
        if (aux > 0 && (aux & 9) == 9 && blSetupAux(pci, aux)) return;
        for (uint32_t b = XIFB_BL_CTL; b <= XIFB_BL_CTL + XIFB_BL_STEP; b += XIFB_BL_STEP) {
            const uint32_t ctl = rd(b), period = rd(b + 4);
            if (ctl == ~0u || !(ctl & (1u << 31)) || !period || period == ~0u) continue;
            fBlCtl = b; fBlPeriod = period;
            // at most a quarter, as i915 guards against tables that say 255; 13/255 where the firmware says nothing
            const int vbt = vbtMinBrightness(pci); uint32_t min = vbt < 0 ? 13 : (uint32_t)vbt;
            PE_parse_boot_argn("xeintelfbblmin", &min, sizeof min);
            if (min > 64) min = 64;
            fBlMin = (uint32_t)((uint64_t)min * period / 255);
            note("XeFBBrightnessMin", "%u/255 (firmware table %d), duty %u", min, vbt, fBlMin);
            note("XeFBBrightness", "PWM %05x ready: period %u, duty %u; waiting for AppleBacklight (PNLF device)", b, period, rd(b + 8));
            return;
        }
        // an OLED panel, most likely. Off unless xeintelfbaux=1: only seen working on two laptops, not on ours
        const bool want = aux > 0 && (aux & 1);
        if (want && !(aux & 8) && blSetupAux(pci, aux)) return;
        note("XeFBBrightness", "off: no PWM left running by the firmware (%08x, %08x)%s", rd(XIFB_BL_CTL), rd(XIFB_BL_CTL + XIFB_BL_STEP),
             want ? ", nor a level over AUX" : "; for an OLED panel try xeintelfbaux=1");
    }
public:
    IODeviceMemory *getApertureRange(IOPixelAperture ap) override {
        if (ap == kIOFBSystemAperture && fBig && modesOn() && fBig) { fBigDev->retain(); return fBigDev; }
        return IONDRVFramebuffer::getApertureRange(ap);
    }
    IODeviceMemory *getVRAMRange() override {
        if (fBig && modesOn() && fBig) { fBigDev->retain(); return fBigDev; }
        return IONDRVFramebuffer::getVRAMRange();
    }
    IOItemCount getDisplayModeCount() override { return modesOn() ? fSizes * fRates : IONDRVFramebuffer::getDisplayModeCount(); }
    IOReturn getDisplayModes(IODisplayModeID *ids) override {
        if (!modesOn()) return IONDRVFramebuffer::getDisplayModes(ids);
        for (uint32_t s = 0; s < fSizes; s++) for (uint32_t r = 0; r < fRates; r++) *ids++ = idOf(s << 4 | r);
        return kIOReturnSuccess;
    }
    IOReturn getCurrentDisplayMode(IODisplayModeID *id, IOIndex *depth) override {
        if (!modesOn()) return IONDRVFramebuffer::getCurrentDisplayMode(id, depth);
        if (id) *id = idOf(fMode);
        if (depth) *depth = 0;
        return kIOReturnSuccess;
    }
    IOReturn setDisplayMode(IODisplayModeID id, IOIndex depth) override {
        uint32_t m;
        if (!modesOn()) return IONDRVFramebuffer::setDisplayMode(id, depth);
        if (!modeOf(id, &m)) return kIOReturnUnsupportedMode;
        if (!fMuxLock) return modeSet(m);
        IOLockLock(fMuxLock);                                          // offline: asked again when the panel is back
        const IOReturn r = fMux.away() ? kIOReturnNotReady : modeSet(m);
        IOLockUnlock(fMuxLock);
        return r;
    }
    IOReturn setStartupDisplayMode(IODisplayModeID id, IOIndex depth) override {
        return (uint32_t)id > XIFB_MODE_ID && modesOn() ? kIOReturnSuccess : IONDRVFramebuffer::setStartupDisplayMode(id, depth);
    }
    IOReturn connectFlags(IOIndex ci, IODisplayModeID id, IOOptionBits *flags) override {
        uint32_t m;
        if (!modeOf(id, &m) || !flags) return IONDRVFramebuffer::connectFlags(ci, id, flags);
        *flags = kDisplayModeValidFlag | kDisplayModeSafeFlag | (m ? 0 : kDisplayModeDefaultFlag);
        return kIOReturnSuccess;
    }
    // every size keeps the firmware's pitch and memory, so a frame is always written to the same place
    IOReturn getPixelInformation(IODisplayModeID id, IOIndex depth, IOPixelAperture ap, IOPixelInformation *pi) override {
        uint32_t m;
        if (!modeOf(id, &m)) return IONDRVFramebuffer::getPixelInformation(id, depth, ap, pi);
        if (ap != kIOFBSystemAperture || depth != 0) return kIOReturnUnsupportedMode;
        *pi = fBasePi; pi->activeWidth = fSize[m >> 4].w; pi->activeHeight = fSize[m >> 4].h;
        return kIOReturnSuccess;
    }
    // XeGfxAccel asks on every frame: the size on screen and the panel's line count, without entering the boot driver
    IOReturn callPlatformFunction(const OSSymbol *fn, bool wait, void *a, void *b, void *c, void *d) override {
        // Kernel-only, explicit lifecycle hook. Prepare returns a retained child.
        // No caller in PR2 automatically publishes or enables the second head.
        if(fn&&fn->isEqualTo("xgHDMIPrepare"))return hdmiPrepare(static_cast<IOService**>(a));
        if(fn&&fn->isEqualTo("xgHDMIActivate"))return hdmiActivate(static_cast<IOService*>(a));
        if(fn&&fn->isEqualTo("xgHDMIStop")){
            if(!fHdmiProfile||!fPowerLock||!fHdmiFb||a!=fHdmiFb)return kIOReturnUnsupported;
            IOLockLock(fPowerLock);const bool ok=hdmiStopLocked();IOLockUnlock(fPowerLock);
            return ok?kIOReturnSuccess:kIOReturnIOError;
        }
        if (fn && a && b && c && fn->isEqualTo("xgModeSize")) {
            if (!modesOn()) return kIOReturnUnsupported;
            const uint32_t m = fMode;
            *(uint32_t *)a = fSize[m >> 4].w; *(uint32_t *)b = fSize[m >> 4].h; *(uint32_t *)c = fSize[0].h;
            return kIOReturnSuccess;
        }
        // "xgScanoutFlip" (GGTT offset, pitch in bytes, nowait, -): plane 1 of pipe A scans out of that range from the
        // next vblank (PLANE_STRIDE then PLANE_SURF, which arms the latch; with PSR the SURF write also leaves self
        // refresh). Pitch 0 goes back to the GOP's surface. Waits for PLANE_SURFLIVE (at most 100 ms; thread context)
        // unless nowait is set: then it only arms, and "xgScanoutLive" (uint32_t *) says whether the last arm is live.
        // Busy: the previous arm has not landed yet. Not ready: a mode change or display sleep holds the GOP's surface.
        // "xgScanoutFlipX": the same for a range in X tiles (pitch a multiple of 512); "xgScanoutTiles" answers that it exists.
        // A framebuffer kext without them refuses both, and XeGfxAccel puts the frame back in rows and copies it.
        if (fn && fn->isEqualTo("xgScanoutFlipX")) return scanoutFlip((uint64_t)(uintptr_t)a, (uint32_t)(uintptr_t)b, c == nullptr, true);
        if (fn && fn->isEqualTo("xgScanoutTiles")) return fR && tilesCapable() && !oddTile(rd(XIFB_P1_CTL)) ? kIOReturnSuccess : kIOReturnUnsupported;
        if (fn && fn->isEqualTo("xgScanoutFlip")) return scanoutFlip((uint64_t)(uintptr_t)a, (uint32_t)(uintptr_t)b, c == nullptr);
        // "xgPipeColour" (const xefb_colour *): linearization, matrix and gamma of pipe A, all three replaced
        if (fn && a && fn->isEqualTo("xgPipeColour")) return colourSet((const xefb_colour *)a);
        // For whatever moves the display mux (xegfxmux=1). "xgMuxSet" (1: let the panel go, off; 2: let it go, link left on; 3, 4:
        // the same, and move the mux through ACPI; 0: take it back): asks and returns. "xgMuxState" (uint32_t *state, int32_t *error):
        // 0 here, 1 leaving, 2 away, 3 coming back. With 1 and 2 the mux may move to the other GPU once the state is 2, and must
        // point here again before 0. With 3 and 4 it comes back after debug.xefb_mux_back seconds, unless asked again once away.
        if (fn && fn->isEqualTo("xgMuxSet")) return muxAsk((uint32_t)(uintptr_t)a, false);
        if (fn && a && fn->isEqualTo("xgMuxState")) {
            if (!fMuxOn) return kIOReturnUnsupported;
            *(uint32_t *)a = fMux.state; if (b) *(int32_t *)b = fMux.err;
            return kIOReturnSuccess;
        }
        if (fn && a && fn->isEqualTo("xgScanoutLive")) { *(uint32_t *)a = fR ? scanoutLive() : 1; return kIOReturnSuccess; }
        return IONDRVFramebuffer::callPlatformFunction(fn, wait, a, b, c, d);
    }
    // The pipe's colour stages, as i915 programs them on display 11 to 13 (icl_load_luts, ilk_update_pipe_csc). Nothing
    // is written until the first table or matrix that does something; from then on the last one is kept and written
    // again after the pipe has been off. The gamma table has 1024 entries of 10 bits; the linearization has 33 of 16 bits
    // on display 11 and 12 and 129 on display 13 (one curve for the three colours: the hardware has no more), and two
    // for input above 1.0. Display 13 with only 33 of them written read the rest of the curve from whatever was there.
    xefb_colour *fCol = nullptr; uint32_t fGmBoot = 0, fCscBoot = 0; bool fColOn = false;
    static int gColSets, gColFlags, gColUs;
    void colourWrite() {   // flipLock held
        const xefb_colour *c = fCol; const uint64_t t0 = mach_absolute_time();
        uint32_t gm = fGmBoot & ~0xc0000003u, cm = fCscBoot & ~(1u << 31);
        if (c->flags & XEFB_COL_PRE) {
            wr(XIFB_PRE_INDEX, 0); wr(XIFB_PRE_INDEX, 1u << 10);
            const uint32_t n = xefb_pre_entries(isDisplay13());
            for (uint32_t i = 0; i < n; i++) wr(XIFB_PRE_INDEX + 4, xefb_lut_at(c->pre, c->preN, 1, i, n));
            wr(XIFB_PRE_INDEX + 4, 1u << 16); wr(XIFB_PRE_INDEX + 4, 1u << 16);
            wr(XIFB_PRE_INDEX, 0); gm |= 1u << 31;
        }
        if (c->flags & XEFB_COL_POST) {
            wr(XIFB_PAL_INDEX, 0); wr(XIFB_PAL_INDEX, 1u << 15);
            for (uint32_t i = 0; i < 1024; i++) wr(XIFB_PAL_INDEX + 4, xefb_lut10(c->post, c->postN, i));
            wr(XIFB_PAL_INDEX, 0);
            for (uint32_t g = 0; g < 3; g++) for (uint32_t k = 0; k < 3; k++) wr(XIFB_PAL_MAX + g * 0x10 + k * 4, 1u << 16);
            gm |= 1u << 30 | 1u;
        }
        if (c->flags & XEFB_COL_CSC) {
            for (uint32_t r = 0; r < 3; r++) {
                const uint32_t *m = c->m + r * 4;
                wr(XIFB_CSC_COEFF + r * 8, xefb_csc_coeff(m[0]) << 16 | xefb_csc_coeff(m[1]));
                wr(XIFB_CSC_COEFF + r * 8 + 4, xefb_csc_coeff(m[2]) << 16);
                wr(XIFB_CSC_COEFF + 0x20 + r * 4, 0); wr(XIFB_CSC_COEFF + 0x30 + r * 4, xefb_csc_off(m[3]));
            }
            cm |= 1u << 31;
        }
        wr(XIFB_GAMMA_MODE, gm); wr(XIFB_CSC_MODE, cm);
        wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));   // latches at the next vblank, and makes a panel in self refresh fetch again
        uint64_t ns = 0; absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns); gColUs = (int)(ns / 1000);
    }
    // PIPE_MISC for a desktop, as i915's bdw_set_pipe_misc: rounding by truncation (bit 8, display 12 on) and the full
    // precision of the pipe with only plane 1 and the cursor (bit 23). Firmware leaves both off and i915 always sets
    // them; the depth and the dither the firmware chose for the panel stay. Off unless asked (debug.xefb_pipe_misc).
    static int gPipeMisc, gPipeMiscWas;
    static constexpr uint32_t kPipeMisc = 0x70030, kMiscBits = 1u << 23 | 1u << 8;
    bool miscCapable() const { return fR && !isMtl() && (isDisplay12() || isDisplay13()); }
    void miscWrite() {   // flipLock held, pipe on
        if (!miscCapable() || !(rd(XIFB_TRANSCONF) & (1u << 31))) return;
        const uint32_t v = rd(kPipeMisc);
        if (gPipeMiscWas < 0) { if (!gPipeMisc) return; gPipeMiscWas = (int)(v & kMiscBits); }
        const uint32_t w = (v & ~kMiscBits) | (gPipeMisc ? kMiscBits : (uint32_t)gPipeMiscWas);
        if (w == v) return;
        wr(kPipeMisc, w); wr(XIFB_P1_SURF, rd(XIFB_P1_SURF));   // as colourWrite: latches with the plane
        XIFBLOG("PIPE_MISC %08x -> %08x", v, w);
    }
    static int pipeMiscCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
    IOReturn colourSet(const xefb_colour *n) {
        if (!fR || n->preN > XEFB_LUT_MAX || n->postN > XEFB_LUT_MAX) return kIOReturnBadArgument;
        if (((n->flags & XEFB_COL_PRE) && n->preN < 2) || ((n->flags & XEFB_COL_POST) && n->postN < 2)) return kIOReturnBadArgument;
        IOLock *l = flipLock(); if (!l) return kIOReturnNoMemory;
        if (!fCol && !n->flags) return kIOReturnSuccess;
        xefb_colour *fresh = fCol ? nullptr : (xefb_colour *)IOMalloc(sizeof *fresh);
        if (!fCol && !fresh) return kIOReturnNoMemory;
        IOLockLock(l);
        if (!fCol) { fGmBoot = rd(XIFB_GAMMA_MODE); fCscBoot = rd(XIFB_CSC_MODE); fCol = fresh; fresh = nullptr; }
        bcopy(n, fCol, sizeof *fCol); fColOn = true; gColFlags = (int)n->flags;
        const bool now = !fFlipHold && !fWsAsleep && fPwrState >= 2;   // else when the pipe is back
        if (now) colourWrite();
        IOLockUnlock(l);
        if (fresh) IOFree(fresh, sizeof *fresh);
        if (gColSets++ < 12) XIFBLOG("colour: linearization %u, gamma %u, matrix %s%s, %d us (GAMMA_MODE %08x, CSC_MODE %08x)",
            n->flags & XEFB_COL_PRE ? n->preN : 0, n->flags & XEFB_COL_POST ? n->postN : 0, n->flags & XEFB_COL_CSC ? "on" : "off",
            now ? "" : " (kept for when the pipe is back)", gColUs, rd(XIFB_GAMMA_MODE), rd(XIFB_CSC_MODE));
        return kIOReturnSuccess;
    }
    uint32_t fGopSurf = 0, fGopStride = 0, fArmedSurf = 0; bool fFlipped = false, fFlipHold = false;
    IOLock *fFlipLock = nullptr;
    IOLock *flipLock() {
        if (!fFlipLock) { IOLock *l = IOLockAlloc(); if (l && !OSCompareAndSwapPtr(nullptr, l, (void * volatile *)&fFlipLock)) IOLockFree(l); }
        return fFlipLock;
    }
    // the last PLANE_SURF written by a flip (or the way back) is the one the plane reads (0: nothing armed)
    bool scanoutLive() { return !fArmedSurf || (rd(0x701ac) & ~0xfffu) == (fArmedSurf & ~0xfffu); }
    // Plane 1's tiling, PLANE_CTL bits 12:10: 0 linear, 1 X (512 bytes by 8 rows). X is there only while a flip of ours
    // put it there (fXTile); the firmware's surface is linear, and anything else is not ours to touch. The watermarks are
    // the linear ones: from display 10 on i915 computes the same for both (skl_compute_plane_wm_params).
    #define XIFB_CTL_TILE  (7u << 10)
    #define XIFB_CTL_TILEX (1u << 10)
    bool fXTile = false;
    bool oddTile(uint32_t ctl) const { return (ctl & XIFB_CTL_TILE) && !(fXTile && (ctl & XIFB_CTL_TILE) == XIFB_CTL_TILEX); }
    // a PLANE_CTL kept from before the picture went off, with the tiling the plane has now: a flip may have gone home meanwhile
    uint32_t tileNow(uint32_t kept) const { return (kept & ~XIFB_CTL_TILE) | (fXTile ? XIFB_CTL_TILEX : 0u); }
    // From display 13 on, a plane that is not linear reads the picture through page tables of its own (i915's DPT,
    // intel_fb_modifier_uses_dpt), which nothing here builds: pixels would be taken for addresses. X tiles stay on display 12.
    bool tilesCapable() const { return isDisplay12() && !isMtl(); }
    IOReturn scanoutArm(uint64_t off, uint32_t pitch, bool x = false) {
        if (pitch && x && !tilesCapable()) return kIOReturnUnsupported;
        if (pitch && (fFlipHold || fWsAsleep || fBlank || fPwrState < 2)) return kIOReturnNotReady;
        if (pitch && fFlipped && !scanoutLive()) return kIOReturnBusy;
        if (pitch && (!fFlipped)) { fGopSurf = rd(XIFB_P1_SURF); fGopStride = rd(XIFB_P1_STRIDE); }
        if (!pitch && !fFlipped) return kIOReturnSuccess;
        if (pitch && ((off & 0x3ffff) || off + 0x1000 > 0x100000000ull || (pitch & (x ? 511u : 63u)) || pitch / 64 > 0x7ffu ||
                      oddTile(rd(XIFB_P1_CTL)))) return kIOReturnBadArgument;
        const uint32_t surf = pitch ? ((uint32_t)off | (fGopSurf & 0xfffu)) : fGopSurf;
        const uint32_t stride = pitch ? ((fGopStride & ~0x7ffu) | pitch / (x ? 512u : 64u)) : fGopStride;
        const uint32_t ctl = rd(XIFB_P1_CTL), want = (ctl & ~XIFB_CTL_TILE) | (pitch && x ? XIFB_CTL_TILEX : 0u);
        if ((fXTile || x) && ctl != want) wr(XIFB_P1_CTL, want);   // latched with the stride by the PLANE_SURF write below
        fXTile = pitch && x;
        wr(XIFB_P1_STRIDE, stride);
        wr(XIFB_P1_SURF, surf);
        fFlipped = pitch != 0; fArmedSurf = surf;
        return kIOReturnSuccess;
    }
    IOReturn scanoutFlip(uint64_t off, uint32_t pitch, bool wait, bool x = false) {
        if (!fR) return kIOReturnNotReady;
        if (pitch) fFlipAsk = mach_absolute_time();
        if (fBig && (!fBigUp || fBigOwn) && !bigShow()) return kIOReturnNotReady;
        IOLock *l = flipLock();
        if (!l) return kIOReturnNoMemory;
        IOLockLock(l);
        const bool was = fFlipped;
        const IOReturn r = scanoutArm(off, pitch, x);
        const uint32_t surf = fArmedSurf;
        IOLockUnlock(l);
        if (r == kIOReturnSuccess && pitch) vblRestFlip();
        if (r != kIOReturnSuccess || !wait || (!pitch && !was)) return r;
        for (int i = 0; i < 100; i++) {
            if ((rd(0x701ac) & ~0xfffu) == (surf & ~0xfffu)) {
                if (fFlipLogs < 16) { fFlipLogs++; XIFBLOG("scanout flip: plane 1 at %08x%s after %d ms", surf, x ? " in X tiles" : "", i); }
                return kIOReturnSuccess;
            }
            IOSleep(1);
        }
        XIFBLOG("scanout flip: PLANE_SURFLIVE %08x, not %08x after 100 ms", rd(0x701ac), surf);
        return kIOReturnTimeout;
    }
    uint32_t fFlipLogs = 0;
    // A mode change or display sleep takes the plane back to the GOP's surface and holds it there until it is over,
    // so the plane never reads a frame XeGfxAccel may unmap meanwhile; its flips are refused (it copies) while held.
    void scanoutHold(bool on, const char *why) {
        IOLock *l = fR ? flipLock() : nullptr;
        if (!l) return;
        IOLockLock(l);
        fFlipHold = on;
        if (on && fFlipped && !fGopMap) gopMap();   // too early when modesOn() tried
        if (!on && fColOn) colourWrite();   // the pipe was off or changed mode
        if (!on) miscWrite();
        const bool back = on && fFlipped;
        // With flips nobody has written there since boot, so it still held the boot logo with its bar half way. Black
        // instead; a copied frame that follows comes after this, since the flip it replaces is refused under this lock.
        if (back && fGopMap) {
            bzero((void *)fGopMap->getVirtualAddress(), fBig ? (size_t)fGopMap->getLength() : (size_t)fBasePi.bytesPerRow * fBasePi.activeHeight);
            __asm__ __volatile__("sfence" ::: "memory");
        }
        if (back) scanoutArm(0, 0);
        const uint32_t surf = fArmedSurf;
        IOLockUnlock(l);
        if (!back) return;
        int i = 0;
        while (i < 50 && (rd(0x701ac) & ~0xfffu) != (surf & ~0xfffu)) { IOSleep(1); i++; }
        XIFBLOG("scanout flip: back to the GOP surface %08x for %s, %s after %d ms", surf, why, i < 50 ? "live" : "NOT live", i);
    }
    IOReturn setAttribute(IOSelect attr, uintptr_t value) override {
        if (fBlPeriod && attr == XIFB_ATTR_BKSV) return kIOReturnSuccess;   // "commit": the PWM already holds the level
        XeHdmiReview::WsAction hdmiWsAction=XeHdmiReview::IgnoreWs;
        if (attr == kIOWindowServerActiveAttribute) {
            static_assert(kIOWSAA_Sleep==4&&kIOWSAA_Hibernate==kIOWSAA_Sleep&&
                          kIOWSAA_DriverOpen==5&&kIOWSAA_StateMask==0xf&&
                          kIOWSAA_Accelerated==1&&kIOWSAA_Unaccelerated==0,"WSAA SDK contract");
            const uint32_t st = (uint32_t)value & kIOWSAA_StateMask;
            hdmiWsAction=XeHdmiReview::wsAction((uint32_t)value);
            if(hdmiWsAction==XeHdmiReview::SleepWs)hdmiTransition(true,true);
            fWsaa = (uint32_t)value; fWsAsleep = st == kIOWSAA_Sleep;
            if (fBig && !fWsAsleep) bigShow();
            XIFBLOG("power: WindowServer WSAA %08lx (state %u)", (unsigned long)value, st);
        }
        if (attr == kIOPowerStateAttribute || attr == kIODriverPowerAttribute) {
            fDiagPwrs = (uint32_t)value; fDiagPwrsMs = sinceDownMs();
            XIFBLOG("power: IOGraphics applies %s %lu, %u ms after setPowerState", attr == kIOPowerStateAttribute ? "pwrs" : "dpow",
                    (unsigned long)value, fDiagPwrsMs);
        }
        const auto r=IONDRVFramebuffer::setAttribute(attr,value);
        if(XeHdmiReview::wsComplete(hdmiWsAction,r,kIOReturnUnsupported))hdmiTransition(false,true);
        return r;
    }
    IOReturn getAttribute(IOSelect attr, uintptr_t *value) override {
        if (attr == kIOHardwareCursorAttribute) { if (value) *value = fCurWanted; return kIOReturnSuccess; }
        if (fBlPeriod && attr == XIFB_ATTR_BKSV && value) {
            // with the screen dark (a sleep, the end of a shutdown) the level that comes back with it, not the 0 of the moment
            *value = blLevel(fBlDark ? fBlSaved[2] : fPanelOff ? fPnl.blduty : blNow());
            return kIOReturnSuccess;
        }
        return IONDRVFramebuffer::getAttribute(attr, value);
    }
    IOReturn setCursorImage(void *img) override {
        if (!fCurWanted) return IONDRVFramebuffer::setCursorImage(img);
        const size_t bytes = XIFB_CUR_DIM * XIFB_CUR_DIM * 4;
        uint32_t *st = (uint32_t *)IOMalloc(bytes); if (!st) return kIOReturnNoMemory;
        bzero(st, bytes);
        IOHardwareCursorDescriptor d; bzero(&d, sizeof d);
        d.majorVersion = kHardwareCursorDescriptorMajorVersion; d.minorVersion = kHardwareCursorDescriptorMinorVersion;
        d.width = XIFB_CUR_DIM; d.height = XIFB_CUR_DIM; d.bitDepth = 32; d.supportedSpecialEncodings = kTransparentEncodedPixel;
        IOHardwareCursorInfo ci; bzero(&ci, sizeof ci);
        ci.majorVersion = kHardwareCursorInfoMajorVersion; ci.minorVersion = kHardwareCursorInfoMinorVersion;
        ci.hardwareCursorData = (UInt8 *)st;
        bool ok = convertCursorImage(img, &d, &ci) && ci.cursorWidth && ci.cursorHeight &&
                  ci.cursorWidth <= XIFB_CUR_DIM && ci.cursorHeight <= XIFB_CUR_DIM;
        if (ok && !curArm()) { IOFree(st, bytes); return kIOReturnUnsupported; }   // the format is recorded; the plane is not free yet
        const unsigned slot = fCurSlot ^ 1u;
        if (ok) {
            curFree(slot);
            // premultiplied ARGB, rows of XIFB_CUR_DIM pixels
            uint32_t *to = fCurKva + slot * (XIFB_CUR_SLOT / 4);
            for (unsigned y = 0; y < XIFB_CUR_DIM; y++)
                for (unsigned x = 0; x < XIFB_CUR_DIM; x++) {
                    uint32_t p = (y < ci.cursorHeight && x < ci.cursorWidth) ? st[y * ci.cursorWidth + x] : 0, a = p >> 24;
                    uint32_t r = (((p >> 16) & 255) * a + 127) / 255, g = (((p >> 8) & 255) * a + 127) / 255, b = ((p & 255) * a + 127) / 255;
                    to[y * XIFB_CUR_DIM + x] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            curFlush(to, XIFB_CUR_SLOT);
        }
        IOFree(st, bytes);
        static unsigned n; if (++n <= 4) XIFBLOG("hw cursor image %u: %s %ux%u", n, ok ? "ok" : "declined", (unsigned)ci.cursorWidth, (unsigned)ci.cursorHeight);
        if (!ok) return kIOReturnUnsupported;
        curDdb();   // once: waits two frames, so here (thread context) and not in setCursorState
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        curPtes(); fCurSlot = slot; fCurImg = true; fCurFrame = rd(0x70040); if (fCurDdb) curRegs(fCurX, fCurY, fCurVis);
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        return kIOReturnSuccess;
    }
    IOReturn setCursorState(SInt32 x, SInt32 y, bool visible) override {
        if (!fCurReady) return IONDRVFramebuffer::setCursorState(x, y, visible);
        IOInterruptState is = IOSimpleLockLockDisableInterrupt(fCurLock);
        if (fCurVis != visible) fCurFrame = rd(0x70040);
        fCurX = x; fCurY = y; fCurVis = visible;
        if (fCurDdb) curRegs(x, y, visible && fCurImg);
        IOSimpleLockUnlockEnableInterrupt(fCurLock, is);
        static unsigned n; if (++n <= 3) XIFBLOG("hw cursor state %u: %d,%d %s", n, (int)x, (int)y, visible ? "shown" : "hidden");
        return kIOReturnSuccess;
    }
    IOService *probe(IOService *provider, SInt32 *score) override {
        int off = 0, on = 0;
        if (PE_parse_boot_argn("-xeintelfboff", &off, sizeof off)) { XIFBLOG("off by boot-arg"); return nullptr; }
        // the kexts stay installed beside Apple's Intel driver, which owns the panel on a normal boot
        if (!PE_parse_boot_argn("xegfxboot", &on, sizeof on) || on != 1) return nullptr;
        // declined for the whole boot, also after xifbGuardQuiet() has allowed the next one
        static bool declined = false;
        if (declined) return nullptr;
        if (xifbGuardTripped()) {
            declined = true; XIFBLOG("boot guard tripped (two starts without WindowServer): declining");
            retain();                                            // never released: the kext must stay for the call below
            if (thread_call_t tc = thread_call_allocate([](thread_call_param_t, thread_call_param_t) { xifbGuardQuiet(); }, nullptr)) {
                uint64_t dl; clock_interval_to_deadline(120, kSecondScale, &dl); thread_call_enter_delayed(tc, dl); }
            return nullptr;
        }
        // without XeGfx nothing would ever be the display pipe WindowServer looks for: the G15 stayed at the Apple logo (24/12, two boots)
        if (xifbNoXeGfx(provider)) {
            declined = true; XIFBLOG("XeGfx declines this boot (its last start was not confirmed): declining too, Apple's basic framebuffer drives the panel");
            return nullptr;
        }
        return IONDRVFramebuffer::probe(provider, score);
    }
    bool start(IOService *provider) override {
        xifbGuardCount();
        if (IOPCIDevice *d = OSDynamicCast(IOPCIDevice, provider)) {
            fDevice=d->configRead16(kIOPCIConfigDeviceID);
            unsigned opt=0,native=0,mux=0,pm=0,noflip=0,sleep=0;
            PE_parse_boot_argn("xeintelfbhdmi",&opt,sizeof opt);
            PE_parse_boot_argn("xegfxboot",&native,sizeof native);
            PE_parse_boot_argn("xegfxmux",&mux,sizeof mux);
            const bool pmExplicit=PE_parse_boot_argn("xegfxpm",&pm,sizeof pm);
            const bool noFlip=PE_parse_boot_argn("-xegfxnoflip",&noflip,sizeof noflip);
            const bool sleepTest=PE_parse_boot_argn("-xefbsleep",&sleep,sizeof sleep);
            if(opt==1&&!XeHdmiReview::pmExplicitOff(pmExplicit,pm))
                XIFBLOG("HDMI opt-in refused: requires explicit xegfxpm=0 (present=%u value=%u)",unsigned(pmExplicit),pm);
            fHdmiWant=XeHdmiReview::pmExplicitOff(pmExplicit,pm)&&XeHdmiProfile::requested(opt,native,noFlip,mux||pm||sleepTest,
                XeHdmiProfile::dellBoard(fDevice,d->configRead8(8),d->configRead32(0x2c)));
        }
        // System Profiler names the GPU from the PCI device's "model"; without it About This Mac shows a bare "Display"
        if (!provider->getProperty("model")) {
            IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
            const char *model = xifbModelName(pci ? pci->configRead16(kIOPCIConfigDeviceID) : 0);
            if (OSData *m = OSData::withBytes(model, (unsigned)strlen(model) + 1)) { provider->setProperty("model", m); m->release(); }
        }
        // System Profiler shows VRAM,totalMB of an Intel PCI device as "VRAM (Dynamic, Max)", else the 15 MB GOP
        // framebuffer. Same size ANV gives its heap: 3/4 of RAM above 4 GB, half below.
        if (!provider->getProperty("VRAM,totalMB")) {
            uint32_t mb = 0; uint64_t ram = 0; size_t len = sizeof ram;
            if (!sysctlbyname("hw.memsize", &ram, &len, nullptr, 0) && ram)
                mb = (uint32_t)((ram <= (4ull << 30) ? ram / 2 : ram / 4 * 3) >> 20);
            if (mb) { provider->setProperty("VRAM,totalMB", (unsigned long long)mb, 32); XIFBLOG("VRAM,totalMB %u", mb); }
        }
        // the guard is for boots that hang: still running 120 s after start clears it. IOGraphics keeps the
        // WindowServer-active attribute and WindowServer's connection skips newUserClient here (N-282 to N-284)
        static thread_call_t tc;
        if (!tc) tc = thread_call_allocate([](thread_call_param_t, thread_call_param_t) { xifbGuardClear(); }, nullptr);
        if (tc) { uint64_t dl; clock_interval_to_deadline(120, kSecondScale, &dl); thread_call_enter_delayed(tc, dl); }
        if (IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider)) {
            if (IOMemoryMap *m = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0)) {
                gRegs = fR = (volatile uint32_t *)m->getVirtualAddress();
                wmLatency(); extFind();
                if (xifbReadEdid(fEdid, &fEdidLen)) {
                    xifbSizeMm(fEdid, fEdidLen, &fMmW, &fMmH);
                    if (!fExt.port) setProperty("built-in-edid", fEdid, (unsigned)fEdidLen);   // for the other GPU's driver of a laptop with a display mux
                    XIFBLOG("EDID %d B, maker %02x%02x product %02x%02x, %ux%u mm", fEdidLen, fEdid[8], fEdid[9], fEdid[11],
                            fEdid[10], fMmW, fMmH);
                }
                else { fEdidLen = 0; XIFBLOG("EDID: read failed over AUX %05x, the display stays unnamed", gAux); }
                XifbStamp s0, s1; uint32_t meas = xifbMeasureHz(&s0, &s1);
                bool dtd = false;
                uint32_t t[NVK5_TIMING_WORDS] = {};
                fHz16 = fEdidLen ? xifbSnapHz(fEdid, fEdidLen, meas, t, &dtd) : meas;
                int nopipe = 0;
                const bool pipe = !dtd && !PE_parse_boot_argn("-xeintelfbnopipetiming", &nopipe, sizeof nopipe) &&
                                  xifbTimingFromPipe(meas, t);
                if (pipe) XIFBLOG("no EDID timing fits the running mode: timing from transcoder A");
                if (dtd || pipe) {
                    bcopy(t, fT, sizeof fT);
                    fTimingOk = t[NVK5_T_PCLK] != 0;
                    if (OSData *rec = OSData::withBytes(t, sizeof t)) { setProperty("NVRMTiming", rec); rec->release(); }
                    XIFBLOG("timing from %s: %ux%u total %ux%u pixel clock %u", dtd ? "EDID" : "transcoder A", t[NVK5_T_HVIS], t[NVK5_T_VVIS],
                            t[NVK5_T_HTOT], t[NVK5_T_VTOT], t[NVK5_T_PCLK]);
                    fClock = xifbRealClock(t[NVK5_T_PCLK], (uint64_t)t[NVK5_T_HTOT] * t[NVK5_T_VTOT], s0, s1); gVblClockHz = (int)fClock;
                    XIFBLOG("pixel clock measured %u (%d ppm; %u frames in %u us, display clock %u us)%s", fClock, (int)(((int64_t)fClock - t[NVK5_T_PCLK]) * 1000000 / t[NVK5_T_PCLK]),
                            s1.frame - s0.frame, s1.at - s0.at, s1.clock - s0.clock, gVblClock ? "" : ", not used (xeintelfbvblclock=0)");
                }
                XIFBLOG("refresh measured %u.%02u Hz, reported %u.%02u Hz", meas >> 16, ((meas & 0xffff) * 100) >> 16,
                        fHz16 >> 16, ((fHz16 & 0xffff) * 100) >> 16);
                fMmio = m;
            }
        }
        fCurWanted = curAlloc(); curArm();
        blSetup(OSDynamicCast(IOPCIDevice, provider));
        if(fHdmiWant&&fR)fHdmiRoute=hdmiVbt(OSDynamicCast(IOPCIDevice,provider));
        fHdmiProfile=XeHdmiProfile::admitted(fHdmiWant,fR!=nullptr,fHdmiRoute);
        if(fHdmiProfile&&!hdmiControllerIdentity(OSDynamicCast(IOPCIDevice,provider)))fHdmiProfile=false;
        if(fHdmiWant)note("XeFBHDMIProfile","admitted=%u port=%u DDC=%u PHY level=%u",
            fHdmiProfile?1u:0u,fHdmiRoute.port,fHdmiRoute.pin,fHdmiRoute.level);
        modeSetup();
        if (fR && (fDsc = dscOn())) XIFBLOG("panel: the firmware sends it a compressed picture (DSC): it is never turned off");
        if(fHdmiProfile){if(fSizes)fSizes=1;if(fRates)fRates=1;}
        if (fR) { recoveryOff("from the start"); wmSetup(); if(!fHdmiProfile)hidpiSetup(); }
        // XeGfxAGDC announces the pipe's colour stages where this says so: displays 12 and 13, whose tables colourWrite()
        // knows (14 has another linearization table, i915 mtl_degamma_lut)
        if (fR && (isDisplay12() || (fDevice & 0xff00) == 0x4600 || (fDevice & 0xff00) == 0xa700)) setProperty("XeFBPipeColour", 7, 32);
        powerNote();
        powerStart();
        if (!fVblLock) fVblLock = IOLockAlloc();
        return IONDRVFramebuffer::start(provider);
    }
    void stop(IOService *provider) override {
        if(fHdmiProfile&&fPowerLock){
            IOLockLock(fPowerLock);fHdmiStopping=true;(void)hdmiStopLocked();
            const bool publishing=fHdmiPublishing;IOLockUnlock(fPowerLock);
            // Never hold the hardware lock across child termination. If
            // attach/start/registration is in flight, its publisher retires
            // the children; the backing pages remain pinned until reboot.
            if(!publishing&&fHdmiFb&&!fHdmiFb->isInactive())fHdmiFb->terminate(0);
            if(!publishing&&fHdmiNub&&!fHdmiNub->isInactive())fHdmiNub->terminate();
        }
        IONDRVFramebuffer::stop(provider);
    }
    bool hasDDCConnect(IOIndex ci) override { return fMux.offline ? false : fEdidLen ? true : IONDRVFramebuffer::hasDDCConnect(ci); }
    IOReturn getDDCBlock(IOIndex ci, UInt32 block, IOSelect type, IOOptionBits opt, UInt8 *data, IOByteCount *len) override {
        if (fMux.offline) return kIOReturnUnsupported;
        if (!fEdidLen) return IONDRVFramebuffer::getDDCBlock(ci, block, type, opt, data, len);
        if (!data || !len || block < 1 || (int)(block * 128) > fEdidLen) return kIOReturnUnsupported;
        IOByteCount n = *len < 128 ? *len : 128; bcopy(fEdid + (block - 1) * 128, data, n); *len = n;
        return kIOReturnSuccess;
    }
    IOReturn getAttributeForConnection(IOIndex ci, IOSelect attr, uintptr_t *value) override {
        if (attr == kConnectionCheckEnable || attr == kConnectionEnable) {
            fMuxAsked = fMuxAsked + 1;
            if (fMux.offline) { if (value) *value = 0; return kIOReturnSuccess; }   // success with 0: the display is not here
        }
        if (fMux.offline && attr == kConnectionSupportsHLDDCSense) return kIOReturnUnsupported;
        if (fEdidLen && attr == kConnectionSupportsHLDDCSense) return kIOReturnSuccess;
        // AppleBacklight passes a zeroed 128 byte block: lowest level at offset 8, highest at offset 16
        if (fBlPeriod && attr == XIFB_ATTR_BKLT && value) { blProfile(); value[1] = 0; value[2] = XIFB_BL_MAX; return kIOReturnSuccess; }
        IOReturn r = IONDRVFramebuffer::getAttributeForConnection(ci, attr, value);
        if (attr == kConnectionCheckEnable || attr == kConnectionEnable) {   // IOGraphics: success with 0 = display offline
            const uint32_t v = value ? (uint32_t)*value : 0xffffffffu;
            if (attr == kConnectionCheckEnable) { fDiagCena = r; fDiagCenaV = v; fDiagCenaN++; } else { fDiagEnab = r; fDiagEnabV = v; }
            if (fDiagConnLogs < 12) { fDiagConnLogs++; XIFBLOG("power: connection %s -> %08x value %u", attr == kConnectionCheckEnable ? "cena" : "enab", r, v); }
            // IOGraphics takes "success, 0" as an offline display: it then neither sends WindowServer kIOFBNS_Sleep nor
            // waits for its ack before powering down (IOFramebuffer::updateOnline, notifyServer). Apple's framebuffers
            // leave cena unanswered (IOFramebuffer's default), which reads as online. A pipe we drive is online.
            if (attr == kConnectionCheckEnable && fR && value && (r != kIOReturnSuccess || !*value)) { *value = 1; r = kIOReturnSuccess; }
        }
        if (fBlPeriod && attr == kConnectionFlags && value) {
            if (r != kIOReturnSuccess) *value = 0;
            *value |= kIOConnectionBuiltIn;
            return kIOReturnSuccess;
        }
        return r;
    }
    IOReturn registerForInterruptType(IOSelect type, IOFBInterruptProc proc, OSObject *target, void *ref, void **iref) override {
        if (type == kIOFBVBLInterruptType && fTimingOk && fVblLock && proc && iref) {
            IOReturn r = kIOReturnNoResources;
            IOLockLock(fVblLock);
            for (auto &v : fVbl) {
                if (v.proc) continue;
                v.target = target; v.ref = ref; v.on = true;
                __atomic_store_n(&v.proc, proc, __ATOMIC_RELEASE);
                if (vblUpdate()) { *iref = &v; r = kIOReturnSuccess; }
                else { v.proc = nullptr; r = kIOReturnNotReady; }
                break;
            }
            IOLockUnlock(fVblLock);
            XIFBLOG("vblank interrupt registration: 0x%x", r);
            return r;
        }
        // asked for in IOFramebuffer::open(); a panel that never leaves has no use for it, so only with xegfxmux=1
        if (type == kIOFBConnectInterruptType && fMuxOn && iref) {
            fConn.target = target; fConn.ref = ref; __atomic_store_n(&fConn.proc, proc, __ATOMIC_RELEASE); *iref = &fConn;
            XIFBLOG("mux: connection handler registered");
            return kIOReturnSuccess;
        }
        return IONDRVFramebuffer::registerForInterruptType(type, proc, target, ref, iref);
    }
    IOReturn unregisterInterrupt(void *iref) override {
        if (Vbl *v = vblSlot(iref)) {
            IOLockLock(fVblLock); v->on = false; v->proc = nullptr; vblUpdate(); IOLockUnlock(fVblLock);
            return kIOReturnSuccess;
        }
        if (iref == &fConn) { __atomic_store_n(&fConn.proc, (IOFBInterruptProc)nullptr, __ATOMIC_RELEASE); return kIOReturnSuccess; }
        return IONDRVFramebuffer::unregisterInterrupt(iref);
    }
    IOReturn setInterruptState(void *iref, UInt32 state) override {
        if (Vbl *v = vblSlot(iref)) {
            IOLockLock(fVblLock); v->on = state == kEnabledInterruptState; vblUpdate(); IOLockUnlock(fVblLock);
            return kIOReturnSuccess;
        }
        if (iref == &fConn) return kIOReturnSuccess;
        return IONDRVFramebuffer::setInterruptState(iref, state);
    }
    // IOGraphics computes the exact frame period from this; the boot NDRV has no timing to give
    IOReturn getTimingInfoForDisplayMode(IODisplayModeID mode, IOTimingInformation *info) override {
        uint32_t m = 0;
        const bool own = modeOf(mode, &m);
        IOReturn r = own && m ? kIOReturnUnsupportedMode : IONDRVFramebuffer::getTimingInfoForDisplayMode(mode, info);
        if (!info || !fTimingOk || (r == kIOReturnSuccess && (info->flags & kIODetailedTimingValid))) return r;
        if (r != kIOReturnSuccess) info->appleTimingID = kIOTimingIDInvalid;
        IODetailedTimingInformationV2 &d = info->detailedInfo.v2;
        bzero(&d, sizeof d);
        d.pixelClock = d.minPixelClock = d.maxPixelClock = frameClock();
        d.horizontalActive = fT[NVK5_T_HVIS]; d.horizontalBlanking = fT[NVK5_T_HTOT] - fT[NVK5_T_HVIS];
        d.horizontalSyncOffset = fT[NVK5_T_HSS] - fT[NVK5_T_HVIS]; d.horizontalSyncPulseWidth = fT[NVK5_T_HSE] - fT[NVK5_T_HSS];
        d.verticalActive = fT[NVK5_T_VVIS]; d.verticalBlanking = (own ? fRate[m & 15].vtot : fT[NVK5_T_VTOT]) - fT[NVK5_T_VVIS];
        d.verticalSyncOffset = fT[NVK5_T_VSS] - fT[NVK5_T_VVIS]; d.verticalSyncPulseWidth = fT[NVK5_T_VSE] - fT[NVK5_T_VSS];
        d.horizontalSyncConfig = fT[NVK5_T_HSYNCPOS] ? kIOSyncPositivePolarity : 0;
        d.verticalSyncConfig = fT[NVK5_T_VSYNCPOS] ? kIOSyncPositivePolarity : 0;
        info->flags = kIODetailedTimingValid;
        if (m >> 4) {
            d.horizontalScaled = fSize[m >> 4].w; d.verticalScaled = fSize[m >> 4].h;
            info->flags |= kIOScalingInfoValid;
        }
        return kIOReturnSuccess;
    }
    IOReturn setAttributeForConnection(IOIndex ci, IOSelect attr, uintptr_t value) override {
        if (fBlPeriod && attr == XIFB_ATTR_BKLT) {
            if (fMux.away() && fPanelOff) fPnl.blduty = blDuty(value);  // for when the panel is back
            else blSet(blDuty(value));
            return kIOReturnSuccess;
        }
        return IONDRVFramebuffer::setAttributeForConnection(ci, attr, value);
    }
    IOReturn getAppleSense(IOIndex ci, UInt32 *sense, UInt32 *primary, UInt32 *extended, UInt32 *displayType) override {
        IOReturn r = IONDRVFramebuffer::getAppleSense(ci, sense, primary, extended, displayType);
        if (fBlPeriod && displayType && !primary && !extended) { *displayType = kPanelTFTConnect; return kIOReturnSuccess; }
        return r;
    }
    // the panel's size and refresh, and ValidForHiRes so the 2x sizes reach Displays settings (I-059 on NVRMFB)
    IOReturn getInformationForDisplayMode(IODisplayModeID mode, IODisplayModeInformation *info) override {
        uint32_t m = 0;
        const bool own = modeOf(mode, &m);
        IOReturn r = IONDRVFramebuffer::getInformationForDisplayMode(own ? fBase : mode, info);
        if (r != kIOReturnSuccess || !info) return r;
        if (fHz16) info->refreshRate = fHz16;
        if (own) {
            info->nominalWidth = fSize[m >> 4].w; info->nominalHeight = fSize[m >> 4].h; info->refreshRate = fRate[m & 15].hz16;
            info->maxDepthIndex = 0;
            if (m) info->flags &= ~kDisplayModeDefaultFlag;
        }
        if (fEdidLen && fMmW && fMmH) { info->imageWidth = (UInt16)fMmW; info->imageHeight = (UInt16)fMmH; }
        if (fSize[m >> 4].w >= fSize[0].w) info->flags |= kDisplayModeValidForHiResFlag;
        // The 4K desktop is called the native size, so that Displays settings lists the panel's own size twice: the 2x
        // desktop and the plain one, "low resolution". With the panel's as the native one both get one name and one line.
        if (gHidpiNative && own && fBig && info->nominalWidth == 2u * fSize[0].w) info->flags |= kDisplayModeNativeFlag;
        return r;
    }
};

OSDefineMetaClassAndStructors(XeGfxIntelFramebuffer, IONDRVFramebuffer)
XeGfxIntelFramebuffer *XeGfxIntelFramebuffer::gFb;
int XeGfxIntelFramebuffer::gDownWaitMs = 2000;
int XeGfxIntelFramebuffer::gScalerFix = 7;
int XeGfxIntelFramebuffer::gVblRest = 1, XeGfxIntelFramebuffer::gVblRestTimes, XeGfxIntelFramebuffer::gVblRestGiven, XeGfxIntelFramebuffer::gVblClock = 1, XeGfxIntelFramebuffer::gVblClockHz;
XifbWhy XeGfxIntelFramebuffer::gWhyNow;
int XeGfxIntelFramebuffer::gRestore = 47;
bool XeGfxIntelFramebuffer::gHidpiNative = false;
int XeGfxIntelFramebuffer::gColSets, XeGfxIntelFramebuffer::gColFlags, XeGfxIntelFramebuffer::gColUs;
SYSCTL_INT(_debug, OID_AUTO, xefb_colour_sets, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gColSets, 0, "times the pipe's colour stages were set");
SYSCTL_INT(_debug, OID_AUTO, xefb_colour_flags, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gColFlags, 0, "in use: 1 linearization, 2 gamma, 4 matrix");
SYSCTL_INT(_debug, OID_AUTO, xefb_colour_us, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gColUs, 0, "last write of the colour stages, us");
SYSCTL_INT(_debug, OID_AUTO, xefb_vbl_rest, CTLFLAG_RW | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gVblRest, 0,
           "vblanks IOGraphics is told of when the picture moves after the panel may have been in self refresh, to take their time again (1, the default, is enough; 0: none; boot-arg xeintelfbvblrest)");
SYSCTL_INT(_debug, OID_AUTO, xefb_vbl_rest_times, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gVblRestTimes, 0, "times the picture moved after such a rest");
SYSCTL_INT(_debug, OID_AUTO, xefb_vbl_rest_given, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gVblRestGiven, 0, "vblanks passed on for it");
SYSCTL_INT(_debug, OID_AUTO, xefb_vbl_clock, CTLFLAG_RW | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gVblClock, 0,
           "1 (default): the length of a frame IOGraphics gets comes from the pixel clock measured at the start, 0: from the panel's EDID; from the next change of mode; boot-arg xeintelfbvblclock");
SYSCTL_INT(_debug, OID_AUTO, xefb_vbl_clock_hz, CTLFLAG_RD | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gVblClockHz, 0, "the pixel clock measured at the start, Hz (the EDID's when it could not be measured)");
SYSCTL_INT(_debug, OID_AUTO, xefb_scaler_fix, CTLFLAG_RW | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gScalerFix, 0,
           "display 13, at the next change of size: 1 underrun recovery off, 2 programmed pipe slots, 4 plane slots");
SYSCTL_INT(_debug, OID_AUTO, xefb_restore, CTLFLAG_RW | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gRestore, 0,
           "after a sleep, give back what the display lost, and only that: 1 panel power sequencer and backlight period, 2 the port's PHY, 4 the cursor, 8 display 12's bus credits and line time; 32 the panel's own brightness settings; 16 says in the log what else changed (default 47; boot-arg xeintelfbrestore)");
SYSCTL_INT(_debug, OID_AUTO, xefb_down_wait_ms, CTLFLAG_RW | CTLFLAG_LOCKED, &XeGfxIntelFramebuffer::gDownWaitMs, 0,
           "longest wait, ms, for WindowServer to blank the display before the framebuffer powers down (0: no wait)");
int XeGfxIntelFramebuffer::powerCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gFb ? (int)gFb->fPower : 0, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    const IOReturn r = gFb ? gFb->powerSet((uint32_t)v) : kIOReturnNotReady;
    return r == kIOReturnSuccess ? 0 : r == kIOReturnUnsupported ? ENOTSUP : EINVAL;
}
int XeGfxIntelFramebuffer::gPipeMisc, XeGfxIntelFramebuffer::gPipeMiscWas = -1;
int XeGfxIntelFramebuffer::pipeMiscCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gPipeMisc, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    if (!gFb || !gFb->miscCapable()) return ENOTSUP;
    if (v < 0 || v > 1) return EINVAL;
    IOLock *l = gFb->flipLock(); if (!l) return ENOMEM;
    IOLockLock(l);
    gPipeMisc = v;
    if (!gFb->fFlipHold && !gFb->fWsAsleep && gFb->fPwrState >= 2) gFb->miscWrite();   // else when the pipe is back
    IOLockUnlock(l);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_pipe_misc, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::pipeMiscCtl, "I",
            "1: the pipe rounds and keeps precision as Linux sets it for a desktop, 0: as the firmware left it (default; boot-arg xeintelfbpipemisc)");
int XeGfxIntelFramebuffer::hdmiProbeCtl(struct sysctl_oid*,void*,int,struct sysctl_req *req){
    auto *f=gFb;if(!f||!f->fHdmiProfile||!f->fPowerLock)return ENOTSUP;
    if(req->newptr){
        char cmd[6]={};
        if(req->newlen!=5&&req->newlen!=6)return EINVAL;
        const int e=SYSCTL_IN(req,cmd,req->newlen);if(e)return e;
        if(memcmp(cmd,"probe",5)||cmd[5])return EINVAL;
    }
    char out[220]={};IOLockLock(f->fPowerLock);
    if(req->newptr){
        if(f->fHdmiState.phase!=XeHdmiProfile::Idle){IOLockUnlock(f->fPowerLock);return EBUSY;}
        f->fHdmiLastResult=f->hdmiReadLocked(f->fHdmiEdid,f->fHdmiEdidLen);
    }
    const auto n=f->fHdmiEdidLen;
    snprintf(out,sizeof out,"status=%u pin=%u level=%u bytes=%u extensions=%u modes=%llx",
        unsigned(f->fHdmiLastResult),f->fHdmiRoute.pin,f->fHdmiRoute.level,n,n>=128?unsigned(f->fHdmiEdid[126]):0u,
        (unsigned long long)XeModes::advertised(f->fHdmiEdid,n));
    IOLockUnlock(f->fPowerLock);return SYSCTL_OUT(req,out,strlen(out)+1);
}
SYSCTL_PROC(_debug,OID_AUTO,xefb_hdmi_probe,CTLTYPE_STRING|CTLFLAG_RW|CTLFLAG_LOCKED|CTLFLAG_KERN,
    nullptr,0,XeGfxIntelFramebuffer::hdmiProbeCtl,"A","Opt-in fixed HDMI DDC probe; reads return cached receipt");
int XeGfxIntelFramebuffer::hdmiPrepareProgressCtl(struct sysctl_oid*,void*,int,struct sysctl_req *req){
    auto *f=gFb;if(!f||!f->fHdmiProfile)return ENOTSUP;
    if(req->newptr)return EPERM;
    const uint32_t step=__atomic_load_n(&f->fHdmiPrepareStep,__ATOMIC_ACQUIRE);
    const uint32_t result=__atomic_load_n(&f->fHdmiPrepareResult,__ATOMIC_ACQUIRE);
    char out[100]={};
    const uint32_t gates=__atomic_load_n(&f->fHdmiPrepareGates,__ATOMIC_ACQUIRE);
    snprintf(out,sizeof out,"PR4-R3 step=%u result=%08x gates=%02x",unsigned(step),unsigned(result),unsigned(gates));
    return SYSCTL_OUT(req,out,strlen(out)+1);
}
SYSCTL_PROC(_debug,OID_AUTO,xefb_hdmi_prepare_progress,CTLTYPE_STRING|CTLFLAG_RD|CTLFLAG_LOCKED,
    nullptr,0,XeGfxIntelFramebuffer::hdmiPrepareProgressCtl,"A","HDMI PR4-R3 one-shot publication progress (no hardware lock)");
int XeGfxIntelFramebuffer::panelTestCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gFb ? (int)gFb->fPanelTestS : 0, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    if (!gFb || !gFb->fPanelCall) return ENXIO;
    if(gFb->fHdmiProfile)return EBUSY;
    if (v < 1 || v > 30) return EINVAL;
    if (gFb->fPanelOff || gFb->fMux.state != XIFB_MUX_HERE || !gFb->panelCapable()) return ENOTSUP;
    gFb->fPanelTestS = (uint32_t)v;
    thread_call_enter(gFb->fPanelCall);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_panel_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::panelTestCtl, "I",
            "test while awake: eDP panel, port, transcoder and PLL off for <s> seconds (1-30), then on with a new link training");
int XeGfxIntelFramebuffer::muxCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gFb && gFb->fMux.state != XIFB_MUX_HERE ? gFb->fMux.mode + (gFb->fMux.moves ? XIFB_MUX_LINK : 0) : 0, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    if (!gFb) return ENXIO;
    if (v < 0 || v > 2 * XIFB_MUX_LINK) return EINVAL;
    return gFb->muxAsk((uint32_t)v, true) == kIOReturnSuccess ? 0 : ENOTSUP;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_mux, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::muxCtl, "I",
            "xegfxmux=1, built-in panel: 0 on this GPU, 1 let go with its power and link off, 2 let go with the link left on, 3 and 4 the same and the mux moved to the other GPU (written again there: it stays)");
int XeGfxIntelFramebuffer::gMuxBackS = 20;
int XeGfxIntelFramebuffer::muxBackCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gMuxBackS, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    if (v < 0 || v > 3600) return EINVAL;
    gMuxBackS = v;
    // not while it is being tried again with the mux back here
    if (gFb && gFb->fMux.away() && !gFb->fMuxStays && gFb->muxComesBack() && (gFb->fMux.moved || !gFb->fMux.moves)) { thread_call_cancel(gFb->fMuxBackCall); gFb->muxTimer(v); }   // counted from now; 0 keeps it there
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_mux_back, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::muxBackCtl, "I",
            "seconds after which a panel let go through debug.xefb_mux is taken back; 0 keeps it on the other GPU");
int XeGfxIntelFramebuffer::muxInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    const size_t n = 1024; char *b = (char *)IOMalloc(n); if (!b) return ENOMEM;
    b[0] = 0; if (gFb) gFb->muxInfo(b, n);
    const int e = SYSCTL_OUT(req, b, strlen(b) + 1); IOFree(b, n); return e;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_mux_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0,
            XeGfxIntelFramebuffer::muxInfoCtl, "A", "where the built-in panel is and how the last change went");
int XeGfxIntelFramebuffer::powerInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    const size_t n = 2048; char *b = (char *)IOMalloc(n); if (!b) return ENOMEM;
    b[0] = 0; if (gFb) gFb->powerInfo(b, n);
    const int e = SYSCTL_OUT(req, b, strlen(b) + 1); IOFree(b, n); return e;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_power, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::powerCtl, "I",
            "screen power saving: bit 0 watermark levels above 0 (bits 8-11 the highest one, 0: all that fit), bit 1 memory-up override off, bit 2 sleep request answers, bit 3 load the DMC firmware (DC states stay off), bit 4 release display power wells 2-5 (pipes B-D off), bit 5 plane and cursor on DBUF slice 1 only, slice 2 off (live only), bit 6 all memory points allowed (QGV/PSF), bit 7 test: black screen (plane and cursor off) for 120 s, bit 12 panel self refresh (PSR1), bit 13 DC5, bit 14 DC6 (both need bits 3, 4 and 12), bit 15 panel, port and PLL off while the display sleeps, bit 16 (with 15) display refclk request off in system sleep, bit 17 (with 16) display core down and DC9 in system sleep");
SYSCTL_PROC(_debug, OID_AUTO, xefb_power_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::powerInfoCtl, "A",
            "what was computed and what the hardware holds");
// Diagnostics, read only: writing an offset picks the register (below 2 MB, 4-byte aligned), reading returns its value
// (-1 before a framebuffer has started). Nothing is ever written to the hardware here.
static uint32_t gRegPeek = 0;
int XeGfxIntelFramebuffer::regCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    if (req->newptr) {
        int a = 0; const int e = SYSCTL_IN(req, &a, sizeof a); if (e) return e;
        if (a < 0 || a >= 0x200000 || (a & 3)) return EINVAL;
        gRegPeek = (uint32_t)a;
    }
    int v = gFb ? (int)gFb->rd(gRegPeek) : -1;
    return SYSCTL_OUT(req, &v, sizeof v);
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_reg, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::regCtl, "I",
            "read one display register: write its offset, read the value");
int XeGfxIntelFramebuffer::sleepInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    const size_t n = 4096; char *b = (char *)IOMalloc(n); if (!b) return ENOMEM;
    b[0] = 0; if (gFb) gFb->sleepInfo(b, n);
    const int e = SYSCTL_OUT(req, b, strlen(b) + 1); IOFree(b, n); return e;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_sleep_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0,
            XeGfxIntelFramebuffer::sleepInfoCtl, "A", "sleep diagnostic (-xefbsleep): display registers on the way down and up");
int XeGfxIntelFramebuffer::auxCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    int v = gFb ? (gFb->fBlAux.kind ? 1 : 0) | (gFb->fBlAux.old ? 2 : 0) | (gFb->fBlAux.noSdp ? 4 : 0) : 0, e = sysctl_handle_int(oidp, &v, 0, req);
    if (e || !req->newptr) return e;
    if (!gFb || !gFb->fBlAux.kind) return ENOTSUP;
    if (v < 0 || v > 7 || !(v & 1)) return EINVAL;
    if (gFb->fPowerLock) IOLockLock(gFb->fPowerLock);
    gFb->auxFlags((uint32_t)v);
    if (gFb->fPowerLock) IOLockUnlock(gFb->fPowerLock);
    return 0;
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_aux, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, nullptr, 0, XeGfxIntelFramebuffer::auxCtl, "I",
            "brightness over AUX (boot-arg xeintelfbaux), from the next time the panel is turned on: 1 in use, +2 as 0.3.0 did it, +4 the panel never lets the video signal override it");
int XeGfxIntelFramebuffer::auxInfoCtl(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
{
    char b[320]; const XifbAuxBl z = {}, &x = gFb ? gFb->fBlAux : z;
    if (!x.kind) snprintf(b, sizeof b, "not in use");
    else snprintf(b, sizeof b, "%s%s | turned on %u, told again %u, found off later %u, given up %u | last: asked %u, says %u, 344 %02x to %02x, hello %u ms (wait %u) | level %u, %u sent, %u failed",
                  x.kind == XifbAuxBl::NITS ? "Intel nits" : "VESA level", x.old ? ", 0.3.0's way" : "", x.ons, x.again, x.late, x.lost, x.asked, x.got, x.was, x.now, x.helloMs,
                  x.wait, x.level, x.sets, x.errs);
    return SYSCTL_OUT(req, b, strlen(b) + 1);
}
SYSCTL_PROC(_debug, OID_AUTO, xefb_aux_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, nullptr, 0,
            XeGfxIntelFramebuffer::auxInfoCtl, "A", "brightness over AUX: how often the panel had to be told again after a wake");
// the first framebuffer to start with registers gets the controls; the kext stays loaded once one has started
void XeGfxIntelFramebuffer::powerStart()
{
    if (gFb || !fR || !(fPowerLock = IOLockAlloc())) return;
    fBlankCall = thread_call_allocate(&XeGfxIntelFramebuffer::blankEnd, this);
    fPanelCall = thread_call_allocate(&XeGfxIntelFramebuffer::panelTest, this);
    fDownCall = thread_call_allocate(&XeGfxIntelFramebuffer::downWait, this);
    gFb = this; fFwClkreq = rd(XIFB_CLKREQ); fFwDcpr2 = rd(XIFB_DCPR2); fFwWells = rd(XIFB_PWR_DRIVER);
    if(fHdmiProfile){sysctl_register_oid(&sysctl__debug_xefb_hdmi_probe);sysctl_register_oid(&sysctl__debug_xefb_hdmi_prepare_progress);}
    sysctl_register_oid(&sysctl__debug_xefb_power); sysctl_register_oid(&sysctl__debug_xefb_power_info); sysctl_register_oid(&sysctl__debug_xefb_reg);
    sysctl_register_oid(&sysctl__debug_xefb_sleep_info); sysctl_register_oid(&sysctl__debug_xefb_panel_test);
    PE_parse_boot_argn("xeintelfbscalerfix", &gScalerFix, sizeof gScalerFix);
    sysctl_register_oid(&sysctl__debug_xefb_scaler_fix); sysctl_register_oid(&sysctl__debug_xefb_pipe_misc);
    int misc = 0;
    if (PE_parse_boot_argn("xeintelfbpipemisc", &misc, sizeof misc) && misc == 1 && miscCapable())
        if (IOLock *l = flipLock()) { IOLockLock(l); gPipeMisc = 1; miscWrite(); IOLockUnlock(l); }
    sysctl_register_oid(&sysctl__debug_xefb_down_wait_ms);
    PE_parse_boot_argn("xeintelfbvblrest", &gVblRest, sizeof gVblRest); sysctl_register_oid(&sysctl__debug_xefb_vbl_rest);
    sysctl_register_oid(&sysctl__debug_xefb_vbl_rest_times); sysctl_register_oid(&sysctl__debug_xefb_vbl_rest_given);
    PE_parse_boot_argn("xeintelfbvblclock", &gVblClock, sizeof gVblClock); sysctl_register_oid(&sysctl__debug_xefb_vbl_clock); sysctl_register_oid(&sysctl__debug_xefb_vbl_clock_hz);
    sysctl_register_oid(&sysctl__debug_xefb_aux); sysctl_register_oid(&sysctl__debug_xefb_aux_info);
    PE_parse_boot_argn("xeintelfbrestore", &gRestore, sizeof gRestore); sysctl_register_oid(&sysctl__debug_xefb_restore);
    sysctl_register_oid(&sysctl__debug_xefb_colour_sets); sysctl_register_oid(&sysctl__debug_xefb_colour_flags); sysctl_register_oid(&sysctl__debug_xefb_colour_us);
    uint32_t v = 0;
    if (PE_parse_boot_argn("xeintelfbpower", &v, sizeof v) && v) { const IOReturn e = powerSet(v); XIFBLOG("power: xeintelfbpower=%x gives 0x%x", v, e); }
    extStart();
    // after xeintelfbpower, before IOFramebuffer::open() asks for the connection interrupt
    uint32_t mux = 0;
    if (PE_parse_boot_argn("xegfxmux", &mux, sizeof mux) && mux == 1) {
        if (!panelCapable()) { note("XeFBMux", "off: display not supported"); return; }
        fMuxLock = IOLockAlloc();
        fMuxCall = thread_call_allocate(&XeGfxIntelFramebuffer::muxRun, this);
        fMuxBackCall = thread_call_allocate(&XeGfxIntelFramebuffer::muxTimeUp, this);
        fMuxWatchCall = thread_call_allocate(&XeGfxIntelFramebuffer::muxWatchFire, this);
        if (!fMuxLock || !fMuxCall || !fMuxBackCall || !fMuxWatchCall) { XIFBLOG("mux: off, no memory"); return; }
        sysctl_register_oid(&sysctl__debug_xefb_mux); sysctl_register_oid(&sysctl__debug_xefb_mux_back); sysctl_register_oid(&sysctl__debug_xefb_mux_info);
        fMuxOn = true; note("XeFBMux", "here");
        uint64_t dl; clock_interval_to_deadline(20, kSecondScale, &dl); thread_call_enter_delayed(fMuxCall, dl);   // only looks for the mux
    }
}
