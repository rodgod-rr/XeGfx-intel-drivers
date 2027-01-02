// XeGfxIntelFB's own source on a simulated laptop. test_xifb_sim.sh makes intelfb.sim.cpp from intelfb.cpp with sed: the four
// functions that touch registers go to the model in hw.h, nothing else changes. This file is macOS: it starts the framebuffer, moves
// the cursor, flips, changes modes, sleeps in each way, and after every step asks whether a picture is really on the panel.
//   sim <machine> <scenario> [-v] [boot-arg=value ...]
#include <cmath>
#include "machines.h"
#include "intelfb.sim.cpp"

struct FakeXe : IOService {                                              // XeGfx: takes the vblank interrupt, maps nothing
    IOReturn callPlatformFunction(const OSSymbol *f, bool, void *a, void *b, void *c, void *) override {
        mayBlock("a call into XeGfx");
        if (f->isEqualTo("xgVblank")) { auto fn = (void (*)(void *))a; hw().vbl = [fn, b] { fn(b); }; hw().vblOn = c != nullptr; }
        return f->isEqualTo("xgVblank") || f->isEqualTo("xgDesktop") ? kIOReturnSuccess : kIOReturnUnsupported;
    }
};
static const Machine *M; static XeGfxIntelFramebuffer *fb; static IOPCIDevice *pci; static std::map<std::string, int> opt;
static uint32_t G(uint32_t o) { return hw().r(o); }
static void step(const std::string &s) { sim().phase = s; if (sim().trace) printf("%10.3f ms  --- %s\n", sim().ns / 1e6, s.c_str()); }
static void idle(unsigned ms) { IOSleep(ms); }

// GGTT pages from there on, and their memory
static uint64_t *pte(uint32_t off) { return (uint64_t *)(hw().bar + 0x800000) + (off >> 12); }
static void mapped(uint32_t off, uint64_t bytes) { Phys *p = physNew(bytes); for (uint64_t i = 0; i < bytes; i += 4096) pte(off)[i >> 12] = (p->pa + i) | 1; }

static unsigned cdclkKhz() {
    static const unsigned div2[4] = { 2, 3, 4, 8 }; const uint32_t ref[4] = { 24000, 19200, 38400, 38400 };
    return (unsigned)((uint64_t)ref[2] * (G(0x46070) & 0xff) / div2[G(0x46000) >> 22 & 3]);
}
// Is there a picture on the panel, and the right one?
static uint32_t asked = 0;                                               // the brightness macOS asked for, 0-65535
static void picture(uint32_t w = 0, uint32_t h = 0, int hz = 0) {
    Hw &k = hw(); idle(80); const uint32_t f0 = k.frames;
    if (!k.lit) { fault("dark: the panel has no power"); return; }
    if (!k.mon) { fault("the monitor is off"); return; }
    if (!k.eq) { fault("dark: the link is not trained"); return; }
    if (!k.scans()) {
        fault(!k.running() ? "dark: the transcoder is off" : (G(0x60404) & 8) && !(G(0x6fa88) >> 31) ? "dark: the transcoder waits for the CMTG, which is off" : "dark: the transcoder has no clock or port");
        return;
    }
    if (k.ext()) {
        if (!k.shown) { fault("dark: the converter does not send the picture on, the link was not trained since the monitor came back"); return; }
        const bool fec = G(0x60540) >> 30 & 1;
        if ((G(0x60540) >> 8 & 7) != 3) fault(str("the port sends a training pattern (%08x)", G(0x60540)));
        if (fec != (k.dpcd[0x120] & 1)) fault(str("garbled: error correction is %s on the port and %s in the monitor", fec ? "on" : "off", fec ? "off" : "on"));
        if ((G(0x78004) >> 31) && !fec) fault("a compressed picture without error correction");
    }
    k.wake(); idle(100);
    if (k.frames < f0 + 2) fault(str("dark: %u frames in 100 ms", k.frames - f0));
    for (uint32_t o : { 0x60000u, 0x60004u, 0x60008u, 0x60014u, 0x60030u, 0x60034u, 0x60040u, 0x60044u, 0x60400u, 0x60410u, k.ddi() })
        if (G(o) != k.fw[o]) fault(str("%05x is %08x, the firmware had %08x", o, G(o), k.fw[o]));
    if ((G(0x6000c) & 0xffff) != M->h - 1 || (G(0x60010) & 0xffff) != M->h - 1) fault(str("the panel gets %u lines", (G(0x6000c) & 0xffff) + 1));
    if (hz) { const unsigned got = (unsigned)(1000000000ull / k.frameNs()); if (abs((int)got - hz) > 1) fault(str("%u Hz, %d asked for", got, hz)); }
    const uint32_t src = G(0x6001c), sw = (src >> 16) + 1, sh = (src & 0xffff) + 1, ctl = G(0x70180), size = G(0x70190), surf = k.live & ~0xfffu;
    if (w && (sw != w || sh != h)) fault(str("the pipe reads %ux%u, the mode is %ux%u", sw, sh, w, h));
    if ((size & 0xffff) + 1 != sw || (size >> 16) + 1 != sh) fault(str("plane 1 is %ux%u, the pipe %ux%u", (size & 0xffff) + 1, (size >> 16) + 1, sw, sh));
    if (!(ctl >> 31)) fault("dark: plane 1 is off");
    if (((ctl ^ k.fw[0x70180]) & 0x1f800000 & ~(1u << 30))) fault(str("plane 1 has another format (%08x)", ctl));
    const unsigned tile = ctl >> 10 & 7; const uint32_t pitch = (G(0x70188) & 0x7ff) * (tile == 1 ? 512 : 64);
    if (tile > 1 || (tile == 1 && M->ver != 12)) fault(str("plane 1 reads tiles of a kind this display cannot (%u)", tile));
    if (pitch < sw * 4) fault(str("rows of %u bytes for %u pixels", pitch, sw));
    if ((G(0x7019c) & ~0xfffu) != surf) fault(str("the plane shows %08x, armed is %08x", surf, G(0x7019c)));
    for (uint64_t o = surf; o < surf + (uint64_t)pitch * sh; o += 4096) if (!(*pte((uint32_t)o) & 1) || !physAt(*pte((uint32_t)o) & 0x7ffffff000ull)) { fault(str("plane 1 reads %08x, where nothing is mapped", (uint32_t)o)); break; }
    const bool scaled = sw != M->w || sh != M->h, sc = G(0x68180) >> 31;
    if (scaled != sc) fault(str("the picture is %ux%u on a %ux%u panel and the scaler is %s", sw, sh, M->w, M->h, sc ? "on" : "off"));
    if (sc && (G(0x68174) != (M->w << 16 | M->h) || G(0x68170))) fault(str("the scaler gives %08x at %08x", G(0x68174), G(0x68170)));
    // memory for the lines: inside the slices that are on, plane and cursor apart, level 0 fits
    const uint32_t b = G(0x7027c), cb = G(0x7017c), lo = b & 0xfff, hi = b >> 16 & 0xfff, wm = G(0x70240); const bool cur = G(0x70080) & 0x27;
    static const uint32_t slice[4] = { 0x45008, 0x44fe8, 0x44300, 0x44304 };
    if (hi <= lo) fault(str("plane 1 has no buffer (%08x)", b));
    for (uint32_t i = lo; i <= hi; i += 512) if (!(G(slice[(i / 1024) & 3]) >> 30 & 1)) { fault(str("plane 1's buffer (%08x) is in a slice that is off", b)); break; }
    if (cur && (cb & 0xfff) <= hi && (cb >> 16 & 0xfff) >= lo) fault(str("the cursor and plane 1 share a buffer (%08x, %08x)", cb, b));
    if (cur && !(G(0x70140) >> 31)) fault("the cursor is on without its watermark");
    if (M->ver >= 13) {                                                  // the memory stops to change speed: the cursor must last as long as the plane (issue 50)
        const uint32_t cs = G(0x70158), ps = G(0x70258), lines = cs >> 14 & 0x1fff, blocks = cs & 0xfff, line = (uint32_t)(((G(0x60000) >> 16) + 1) * 1000000ull / (M->pclk / 1000));   // ns
        if (cur && !(cs >> 31)) fault("the cursor is on without its watermark for the memory's change of speed");
        if (cur && lines < (ps >> 14 & 0x1fff)) fault(str("the cursor holds %u lines while the memory changes speed, plane 1 holds %u", lines, ps >> 14 & 0x1fff));
        if (cur && lines * line < (hw().lat[0] & 0xff) * 1000 + hw().sagv * 1000) fault(str("the cursor lasts %u ns, the memory stops for %u us", lines * line, (hw().lat[0] & 0xff) + hw().sagv));
        if (cur && (blocks < lines * 3 - 2 || blocks + (blocks + 9) / 10 + 1 > (cb >> 16 & 0xfff) - (cb & 0xfff) + 1)) fault(str("the cursor's watermark %08x and its buffer %08x do not go together", cs, cb));
        if (hi > lo && (ps & 0xfff) + ((ps & 0xfff) + 9) / 10 + 1 > hi - lo + 1) fault(str("plane 1's watermark %08x for %u blocks", ps, hi - lo + 1));
        if (!(G(0x70038) >> 30 & 1)) fault("the pipe's own recovery is on, which this display must not use");
    }
    if (!(wm >> 31) || (wm & 0xfff) > hi - lo + 1) fault(str("plane 1's watermark %08x for %u blocks", wm, hi - lo + 1));
    const uint64_t rate = (uint64_t)M->pclk * (sc ? (uint64_t)sw * sh * 1000 / (M->w * M->h) : 1000) / 1000000;
    if (2ull * cdclkKhz() * 1001 / 1000 < rate) fault(str("CDCLK of %u kHz for %llu kHz of pixels", cdclkKhz(), (unsigned long long)rate));
    const bool aux = hw().ext() || hw().forgets && (hw().dpcd[0x721] & 3) == 2;        // the panel does not look at the PWM
    if (const uint32_t p = k.pwm; !aux && (!(G(p) >> 31) || !G(p + 4) || !G(p + 8))) fault(str("no light: PWM %05x %08x, %u of %u", p, G(p), G(p + 8), G(p + 4)));
    if ((G(0x78004) >> 31) != (k.dpcd[0x160] & 1u)) fault(str("garbled: the pipe %s its picture and the panel is told %02x", G(0x78004) >> 31 ? "compresses" : "does not compress", k.dpcd[0x160]));
    if (!hw().ext() && !(G(0xc7204) & 4)) fault("no light: the panel's backlight is not enabled");
    if (hw().forgets && asked) if (const double g = hw().glow(), w = 13 / 255. + asked / 65535. * 242 / 255; g < w - .01 || g > w + .01) fault(str("the panel shines at %.0f %%, %.0f %% was asked for (DPCD 721 %02x)", g * 100, w * 100, hw().dpcd[0x721]));
}

// everything set up, to see what a sleep changed. Not what counts, says or arms: status, counters, AUX, PSR, DC states, surfaces
static std::map<uint32_t, uint32_t> settings() {
    std::map<uint32_t, uint32_t> v; Hw &k = hw();
    static const std::pair<uint32_t, uint32_t> no[] = { { 0x4421c, 0x44220 }, { 0x44408, 0x4440c }, { 0x45504, 0x45524 }, { 0x4a400, 0x4a480 }, { 0x4a484, 0x4a490 }, { 0x60840, 0x60870 }, { 0x64010, 0x64028 }, { 0x64310, 0x64328 }, { 0x64410, 0x64428 }, { 0x64510, 0x64528 }, { 0x6fa88, 0x6fa8c },
        { 0x70000, 0x70004 }, { 0x70040, 0x7004c }, { 0x70058, 0x7005c }, { 0x7019c, 0x701a0 }, { 0x701ac, 0x701b0 }, { 0x70084, 0x7008c }, { 0x700ac, 0x700b0 }, { 0x80000, 0x90000 }, { 0x101000, 0x101010 }, { 0x138124, 0x138130 } };
    for (uint32_t o = 0x42000; o < 0x170000; o += 4) {
        bool skip = false; for (auto &n : no) skip |= Hw::in(o, n.first, n.second);
        if (!skip && k.r(o)) v[o] = k.r(o);
    }
    return v;
}
// a power cut changes these too, and the XPS 13 9320's picture came back all the same (issue 39): only the bits given count
static const std::map<uint32_t, uint32_t> cutOnly = { { 0x162100, 1u << 31 }, { 0x162014, 1u << 4 }, { 0x162028, 0 }, { 0x162104, 0x00ff00ff }, { 0x162120, 1u << 24 }, { 0x162804, 3u << 20 }, { 0x1628a0, 7u << 29 },
    { 0x64c00, 1u << 23 }, { 0xc2000, 0x80 }, { 0xc2020, 0 } };
static void same(const std::map<uint32_t, uint32_t> &a, const std::map<uint32_t, uint32_t> &b, bool cut = false) {
    std::set<uint32_t> all; for (auto &x : a) all.insert(x.first); for (auto &x : b) all.insert(x.first);
    for (uint32_t o : all) {
        const uint32_t x = a.count(o) ? a.at(o) : 0, y = b.count(o) ? b.at(o) : 0;
        if (o == 0x60404 && (x & 8) && y == (x & ~8u)) continue;         // the CMTG is left for good (issue 39)
        if (o == 0x46430 && y == (x | 1u << 15)) continue;               // Wa_16013190616 stays
        if (o == 0x46014 || o == 0x46010) { if ((x ^ y) & 0xcc000000) fault(str("%05x was %08x, is %08x after the sleep", o, x, y)); continue; }
        if ((o == 0x45444 || o == 0x45454) && y == (x | 2)) continue;    // the driver's own request beside the firmware's
        if (Hw::in(o, 0x68170, 0x68198) && !(G(0x68180) >> 31)) continue; // what a scaler that is off holds
        if ((o == 0x60800 || o == 0x60900) && !((x | y) >> 31)) continue; // self refresh, off before and after
        if (cut && Hw::in(o, 0xc8250, 0xc825c) && hw().forgets && (hw().dpcd[0x721] & 3) == 2) continue;   // a PWM the panel does not look at
        if (cut && cutOnly.count(o) && !((x ^ y) & cutOnly.at(o))) continue;
        if (x != y) fault(str("%05x was %08x, is %08x after the sleep", o, x, y));
    }
}

// --- what macOS does ---
// IOFramebuffer::handleVBL: it notes the time of the vblank and has the interrupt turned off, from its work loop
static struct { void *ref = nullptr; uint64_t at = 0; unsigned n = 0; bool off = false; } gfx;
static void handleVBL(OSObject *, void *) {
    gfx.at = sim().ns; gfx.n++;
    if (!gfx.off) { gfx.off = true; after(0, [] { gfx.off = false; if (gfx.ref) fb->setInterruptState(gfx.ref, 0); }); }
}
static void boot() {
    static std::vector<uint8_t> store(33u << 20); uint8_t *bar = (uint8_t *)(((uintptr_t)store.data() + 0xffffff) & ~(uintptr_t)0xffffff);
    hw().edid = makeEdid(*M); hw().boot(*M, bar);
    const uint64_t bytes = (uint64_t)M->w * 4 * M->h; Phys *gop = physNew(bytes, 0x4000000000ull);
    for (uint64_t i = 0; i < bytes; i += 4096) pte(0)[i >> 12] = (gop->pa + i) | 1;
    services()["XeGfxResident"] = new FakeXe;
    auto *panel = new IOService; auto *pnlf = new IOService; pnlf->setProperty("_UID", "19"); panel->provider = pnlf;
    auto *tab = new OSDictionary; panel->setProperty("ApplePanels", tab); services()["AppleIntelPanel"] = panel;
    pci = new IOPCIDevice; pci->dev = M->dev; pci->bar = bar;
    fb = new XeGfxIntelFramebuffer; fb->gop = IODeviceMemory::withRange(gop->pa, bytes);
    fb->pix.activeWidth = M->w; fb->pix.activeHeight = M->h; fb->pix.bytesPerRow = M->w * 4; fb->pix.bitsPerPixel = 32; fb->pix.bitsPerComponent = 8; fb->pix.componentCount = 3; fb->pix.pixelType = kIORGBDirectPixels;
    step("start"); SInt32 score = 0;
    if (!fb->probe(pci, &score) || !fb->start(pci)) { fault("the framebuffer does not start"); return; }
    idle(50); picture();
    // IOFramebuffer::open()
    step("open"); IODisplayModeID id = 0; IOIndex d = 0; IOPixelInformation pi; std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data());
    fb->getCurrentDisplayMode(&id, &d); fb->getPixelInformation(id, d, kIOFBSystemAperture, &pi);
    uintptr_t hwCur = 0; fb->getAttribute(kIOHardwareCursorAttribute, &hwCur);
    fb->registerForInterruptType(kIOFBVBLInterruptType, handleVBL, fb, nullptr, &gfx.ref); if (gfx.ref) fb->setInterruptState(gfx.ref, 1);
    if (hwCur) { fb->setCursorImage((void *)1); fb->setCursorState(100, 100, true); }
    fb->setAttribute(kIOWindowServerActiveAttribute, kIOWSAA_Accelerated); fb->setAttributeForConnection(0, XIFB_ATTR_BKLT, 40000); asked = 40000;
    idle(100); picture();
}
static bool flip(uint32_t off, uint32_t pitch, bool x = false, bool nowait = false) {
    const OSSymbol *f = OSSymbol::withCStringNoCopy(x ? "xgScanoutFlipX" : "xgScanoutFlip"); const IOReturn r = fb->callPlatformFunction(f, false, (void *)(uintptr_t)off, (void *)(uintptr_t)pitch, (void *)(uintptr_t)nowait, nullptr); f->release(); return r == kIOReturnSuccess;
}
static void use() {                                                      // a few frames of a desktop
    IOPixelInformation pi; IODisplayModeID id; IOIndex d; fb->getCurrentDisplayMode(&id, &d); fb->getPixelInformation(id, d, kIOFBSystemAperture, &pi);
    for (int i = 0; i < 6; i++) { fb->setCursorImage((void *)(uintptr_t)(i + 2)); fb->setCursorState(50 + i * 9, 60 + i, true); flip(0x10000000u + (uint32_t)(i & 1) * 0x4000000u, pi.bytesPerRow); idle(17); }
}
static void wsaa(uint32_t v) { fb->setAttribute(kIOWindowServerActiveAttribute, v); }
static void to(unsigned long s, unsigned blankMs = 250) {                // a power change as PM and WindowServer make it
    const int acks = fb->acks; fb->powerStateWillChangeTo(s == 2 ? kIOPMDeviceUsable : 0, s, fb);
    if (s < 2 && fb->pmState == 2 && blankMs) after(blankMs, [] { wsaa(kIOWSAA_Sleep); });
    const IOReturn r = fb->setPowerState(s, fb);
    if (r != kIOPMAckImplied) { unsigned ms = 0; while (fb->acks == acks && ms < 20000) { idle(10); ms += 10; } if (fb->acks == acks) fault("the power change is never acknowledged"); }
    if (fb->pmState != s) fault(str("power state %lu, %lu asked for", fb->pmState, s));
    if (s == 2) { wsaa(kIOWSAA_Accelerated); idle(60); }
}
enum Way { DISPLAY, KEEPS, S3, DARK };
static void sleepOnce(Way w, const std::string &name) {
    const auto was = settings(); IODisplayModeID id; IOIndex d; fb->getCurrentDisplayMode(&id, &d);
    step(name + ", down"); to(1); idle(300);
    if (w != DISPLAY) { to(0); if (hw().r(0x45504) & 8 && hw().lit) fault("DC9 with the panel lit"); sim().slept += 60000000000ull; if (w == S3) hw().cut(); }
    if (w == DARK) { step(name + ", dark wake"); to(1); idle(2000); to(0); sim().slept += 60000000000ull; }
    step(name + ", up"); to(2); picture(); same(was, settings(), w == S3);
    step(name + ", in use"); use(); picture();
}
static void modes() {
    std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data()); IODisplayModeID was; IOIndex d; fb->getCurrentDisplayMode(&was, &d);
    ids.push_back(was);
    for (IODisplayModeID id : ids) {
        IODisplayModeInformation in; IOPixelInformation pi; fb->getInformationForDisplayMode(id, &in); fb->getPixelInformation(id, 0, kIOFBSystemAperture, &pi);
        const int hz = (int)((in.refreshRate + 0x8000) >> 16);
        step(str("mode %ux%u at %d Hz", (unsigned)in.nominalWidth, (unsigned)in.nominalHeight, hz));
        if (const IOReturn e = fb->setDisplayMode(id, 0)) { fault(str("the mode is refused: %x", e)); continue; }
        wsaa(kIOWSAA_Accelerated); picture(pi.activeWidth, pi.activeHeight, hz); use(); picture(pi.activeWidth, pi.activeHeight, hz);
        if (opt["modesleep"]) sleepOnce(opt["modesleep"] == 3 ? S3 : opt["modesleep"] == 2 ? KEEPS : DISPLAY, sim().phase + ", sleep");
    }
}
static void light() {
    step("brightness"); uintptr_t v = 0;
    for (uint32_t l : { 65535u, 30000u, 600u, 40000u }) {
        fb->setAttributeForConnection(0, XIFB_ATTR_BKLT, l); fb->getAttribute(XIFB_ATTR_BKSV, &v); asked = l > 5000 ? l : 0; picture();
        if (v > l || (l > 5000 && v + 8 < l)) fault(str("the level is %u and reads back %lu", l, (unsigned long)v));
    }
    step("brightness, display asleep"); to(1); to(0); fb->getAttribute(XIFB_ATTR_BKSV, &v);
    if (v + 8 < 40000) fault(str("asleep the level reads %lu, it was 40000 (issue 41)", (unsigned long)v));
    step("brightness, awake again"); to(2); picture(); fb->getAttribute(XIFB_ATTR_BKSV, &v); if (v + 8 < 40000 || v > 40000) fault(str("after waking the level is %lu, it was 40000", (unsigned long)v));
}

// the display macOS attaches: what the slider asks for, and the level kept in NVRAM as Apple's kext left it (issue 41)
struct SimDisplay : IOService { const char *cls() const override { return "AppleBacklightDisplay"; } };
static int keptAfter(int kept, int asked) {                              // -1: no such entry
    static IOService connect; static SimDisplay d; auto &o = *IORegistryEntry::options();
    connect.clients = { &d }; fb->clients = { &connect };
    auto *v = OSNumber::withNumber((unsigned)asked, 32); auto *one = new OSDictionary, *all = new OSDictionary;
    one->setObject("value", v); if (asked >= 0) all->setObject("linear-brightness-probe", one); d.props.setObject("IODisplayParameters", all); v->release(); one->release(); all->release();
    if (auto i = o.props.m.find("backlight-level"); i != o.props.m.end()) { i->second->release(); o.props.m.erase(i); }
    const uint8_t b[2] = { (uint8_t)kept, (uint8_t)(kept >> 8) }; if (kept >= 0) o.setProperty("backlight-level", (void *)b, 2);
    fb->systemWillShutdown(0xe0000250);
    auto *k = OSDynamicCast(OSData, o.getProperty("backlight-level")); fb->clients.clear();
    return k ? k->v.size() == 2 ? k->v[0] | k->v[1] << 8 : -2 : -1;
}
static void keeps() {
    step("the level kept for the next start");
    struct { int kept, asked, want; } T[] = { { 9463, 6141, 6141 }, { 14572, 9457, 9457 }, { 4958, 4958, 4958 }, { 3000, 4958, 3000 }, { 9463, 0, 9463 }, { 9463, -1, 9463 },
                                              { 9463, 70000, 9463 }, { -1, 6141, -1 }, { 2, 1, 1 }, { 65535, 256, 256 } };
    for (auto &t : T) if (const int k = keptAfter(t.kept, t.asked); k != t.want) fault(str("kept %d with the slider at %d: %d, not %d (issue 41)", t.kept, t.asked, k, t.want));
}

// The time IOGraphics has for the vblank, against the frames the pipe really makes, while a picture moves after a rest
static void fine(unsigned us) { for (; us; us -= std::min(us, 100u)) { pass(std::min(us, 100u) * 1000ull); runDue(); } }
static double apart() {                                                  // ms, the nearest vblank worked out from gfx.at to the real one
    const double f = hw().frameNs() / 1e6, d = std::fmod(std::fabs((double)hw().frameAt - (double)gfx.at) / 1e6, f); return std::min(d, f - d);
}
static unsigned turn = 0;
static bool move() { return flip(0x10000000u + (turn++ & 1) * 0x4000000u, M->w * 4, false, true); }
static void vblanks() {
    Hw &k = hw(); const unsigned f = (unsigned)(k.frameNs() / 1000), idleN = k.r(0x60800) & 15; k.extraNs = 3000000; k.skewNs = 4100000;
    for (int turnN = 1; turnN <= 5; turnN++) {
        step(str("a picture moves after a rest, %d", turnN)); fine(400000 + turnN * 2300);
        if (!k.psrOn) { fault("the panel does not rest"); return; }
        if (turnN == 4) { fb->setCursorState(300, 300, true); fine(2 * f); }   // the pointer woke it, not the frame
        const int given = XeGfxIntelFramebuffer::gVblRestGiven;
        for (int i = 0; i < 40; i++) {
            if (!move()) fault("a frame is refused");
            fine(f);
            if (i == 2 && apart() > 0.35) fault(str("the time of the vblank is %.1f ms off", apart()));
            if (i == 4 && k.vblOn) fault("the interrupt stays on");
        }
        if (XeGfxIntelFramebuffer::gVblRestGiven - given != XeGfxIntelFramebuffer::gVblRest) fault(str("%d vblanks passed on for one rest", XeGfxIntelFramebuffer::gVblRestGiven - given));
        const uint32_t at = k.frames; while (!k.psrOn && k.frames < at + 40) fine(1000);
        if (k.frames - at > idleN + 1) fault(str("the panel rests only after %u frames", k.frames - at));
    }
    step("a film at 24 frames a second"); for (int i = 0; i < 4; i++) { move(); fine(41667); }
    const int was = XeGfxIntelFramebuffer::gVblRestTimes; for (int i = 0; i < 48; i++) { move(); fine(41667); }
    if (XeGfxIntelFramebuffer::gVblRestTimes != was) fault("a film counts as a rest, the interrupt never stops");
    step("a clock that moves once a second"); const unsigned n = gfx.n; for (int i = 0; i < 5; i++) { fine(1000000); move(); } fine(5 * f);
    if (gfx.n != n) fault(str("%u vblanks for frames that stand alone", gfx.n - n)); if (k.vblOn) fault("the interrupt stays on");
    step("the display sleeps right after a frame"); fine(400000); k.extraNs = k.skewNs = 0; sysctlSet("xefb_down_wait_ms", 0); move(); to(1, 0); idle(300); if (k.vblOn) fault("the interrupt stays on"); to(2); picture();
}

// The length of a frame as IOGraphics works it out (setVBLTiming), against the pipe's, in every mode: with the measured clock and without
static void clocks() {
    Hw &k = hw(); std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data()); const bool lost = opt["lost"];
    for (int on : { sim().args.count("xeintelfbvblclock") ? 1 : 0, 0, 1 }) {
        if (sysctlSet("xefb_vbl_clock", on)) fault("the switch is refused");
        for (IODisplayModeID id : ids) {
            step(str("mode %x, the measured clock %s", (unsigned)id, on ? "used" : "not used")); if (fb->setDisplayMode(id, 0)) { fault("the mode is refused"); continue; } idle(60);
            IOTimingInformation t; memset(&t, 0, sizeof t); if (fb->getTimingInfoForDisplayMode(id, &t)) { fault("no timing"); continue; }
            const auto &d = t.detailedInfo.v2; const uint64_t px = (uint64_t)(d.horizontalActive + d.horizontalBlanking) * (d.verticalActive + d.verticalBlanking);
            if (d.minPixelClock != d.pixelClock || d.maxPixelClock != d.pixelClock) fault("a pixel clock with a range: IOGraphics works nothing out");
            // a clock over 655.35 MHz has no room in an EDID timing: there the kext always gave its own measure of the refresh rate, a rough one
            const bool rough = M->pclk / 10000 > 0xffff, good = on && !lost;
            const double off = (px * 1e9 / d.pixelClock / (double)k.frameNs() - 1) * 1e6, want = good || rough ? 0 : k.fast;
            if (std::fabs(off - want) > (good ? 12 : rough ? 1500 : 60)) fault(str("a frame is %.0f ppm off, %.0f expected", off, want));
        }
    }
}

// A monitor on DisplayPort (issue 42): it has a name and more than one rate, and whoever switches it off finds the picture when it is back
static void monitor() {
    Hw &k = hw(); k.standby = opt["standby"];
    step("its name"); UInt8 d[128]; IOByteCount n = sizeof d;
    if (fb->getDDCBlock(0, 1, kDDCBlockTypeEDID, 0, d, &n) || memcmp(d, k.edid.data(), 128)) fault("the monitor's EDID is not read");
    std::set<int> hz; std::vector<IODisplayModeID> ids(fb->getDisplayModeCount()); fb->getDisplayModes(ids.data());
    for (IODisplayModeID id : ids) { IODisplayModeInformation in; fb->getInformationForDisplayMode(id, &in); hz.insert((int)((in.refreshRate + 0x8000) >> 16)); }
    if (k.port != 6 && hz.size() < 2) fault("the monitor's other refresh rate is not offered");
    step("a minute of use"); const unsigned off0 = k.portOffs; for (int i = 0; i < 12; i++) { use(); idle(5000); } picture(); if (k.portOffs != off0) fault("a link that is up is trained again");
    for (unsigned s : { 3u, 10u, 65u }) {
        step(str("the monitor is off for %u s", s)); k.monitor(false); for (unsigned i = 0; i < s; i++) { flip(0x10000000u + (i & 1) * 0x4000000u, M->w * 4); idle(1000); }
        step(str("the monitor is on again after %u s", s)); k.monitor(true); idle(k.standby ? 11000 : 5000); picture(); use(); picture();
    }
    const unsigned off1 = k.portOffs; step("a minute later"); for (int i = 0; i < 12; i++) { use(); idle(5000); } picture(); if (k.portOffs != off1) fault("a link that is up is trained again");
    step("off while the display sleeps"); to(1); k.monitor(false); idle(6000); k.monitor(true); idle(3000); to(2); idle(5000); picture();
    step("a monitor that never trains"); const unsigned off2 = k.portOffs; k.noLock = true; k.monitor(false); idle(5000); k.monitor(true); k.sinkReset(); k.cr = k.eq = false; idle(300000);
    if (k.portOffs - off2 > 72) fault(str("the port was turned off %u times in five minutes", k.portOffs - off2));
    step("and then it does"); k.noLock = false; idle(35000); picture();
}

int main(int argc, char **argv) {
    std::string what = argc > 2 ? argv[2] : ""; for (auto &m : machines()) if (argc > 1 && !strcmp(argv[1], m.name)) M = &m;
    if (!M) { printf("sim <machine> <scenario> [-v] [boot-arg=value]\n"); return 2; }
    sim().args["xegfxboot"] = 1;
    for (int i = 3; i < argc; i++) {
        std::string a = argv[i]; const size_t e = a.find('=');
        if (a == "-v") sim().trace = true; else if (a[0] == '+') opt[a.substr(1, e - 1)] = atoi(a.c_str() + e + 1);
        else sim().args[a.substr(0, e)] = e == std::string::npos ? 1 : strtol(a.c_str() + e + 1, nullptr, 0);
    }
    hw().noLatency = opt["nolatency"];                                   // the power controller does not give the memory's latencies
    hw().forgets = opt["forgets"];                                       // a panel that forgets who sets its brightness (issue 43)
    hw().oneWrite = opt["onewrite"];                                     // a panel that wants pattern and levels in one message (issue 46)
    hw().ownEntry = opt["entry"]; hw().wantPair = opt["pair"]; hw().wantTable = opt["table"]; hw().wantTps4 = opt["tps4"];   // what a panel may ask for once it was off (issue 60)
    hw().wantArmed = opt["armed"]; hw().wantName = opt["name"]; hw().wantKept = opt["kept"];
    hw().noLock = opt["nolock"];                                         // a panel that never gets symbol lock once it was off (issue 46)
    hw().flaky = opt["flaky"]; hw().remux = opt["remux"]; hw().dsc = opt["dsc"];   // hw.h says what each is
    hw().fast = opt["fast"]; hw().dispFast = opt["dispfast"]; hw().noStamp = opt["nostamp"];   // the clocks, ppm (xifb_vblclock.h)
    if (opt["slow"]) hw().earMs = (unsigned)opt["slow"];
    if (opt["pwm2"]) hw().pwm = 0xc8350;
    boot(); mapped(0x10000000, 0x3000000); mapped(0x14000000, 0x3000000); step("in use"); use(); picture();
    step("a picture in X tiles"); { const bool took = flip(0x10000000, (M->w * 4 + 511) / 512 * 512, true); idle(40); if (took != (M->ver == 12)) fault(took ? "X tiles are taken on a display that cannot read them" : "X tiles are refused"); picture(); use(); picture(); }
    if (what == "modes") modes();
    else if (what == "monitor") monitor();
    else if (what == "light") light();
    else if (what == "panel") { for (int i = 0; i < 2; i++) { step("panel test"); const auto was = settings(); if (const int e = sysctlSet("xefb_panel_test", 2)) fault(str("the panel test is refused: %d", e)); idle(5000); picture(); same(was, settings()); use(); picture(); } }
    else if (what == "sleep") for (int i = 1; i <= 2; i++) { sleepOnce(DISPLAY, str("display sleep %d", i)); sleepOnce(KEEPS, str("sleep with the power kept %d", i)); sleepOnce(DARK, str("sleep with a dark wake %d", i)); }
    else if (what == "s3") for (int i = 1; i <= 2; i++) { sleepOnce(S3, str("S3 %d", i)); sleepOnce(DISPLAY, str("display sleep after S3 %d", i)); }
    else if (what == "end") {                                            // the session ends with a picture in tiles on the plane, then the Mac turns off: no stripes on the way (WhateverXe 282)
        step("the session ends"); flip(0x10000000, (M->w * 4 + 511) / 512 * 512, M->ver == 12); idle(20); wsaa(0); idle(200); picture();
        if (!hw().ext()) keeps(); step("shutdown"); fb->systemWillShutdown(0xe0000250); idle(100); picture(); to(1); to(0); idle(300);
        if (hw().glow() > 0) fault("the backlight stays on");
    }
    else if (what == "vblank") vblanks();
    else if (what == "clock") clocks();
    else if (what != "start") { printf("no scenario %s\n", what.c_str()); return 2; }
    for (uint32_t o : hw().odd) fault(str("register %05x is not in the model", o));
    for (auto &f : sim().faults) printf("  %s\n", f.c_str());
    printf("%s %s %s: %zu faults, %u frames, %lu trainings, %.1f s\n", sim().faults.empty() ? "ok  " : "FAIL", M->name, what.c_str(), sim().faults.size(), hw().frames, hw().trainings, sim().ns / 1e9);
    return !sim().faults.empty();
}
