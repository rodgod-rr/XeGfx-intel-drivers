// xifb_mux_acpi.h against small ACPI trees: which output is taken for the mux, and what is asked of it.
// <wtl> project: xegfx </wtl>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
typedef int IOReturn; typedef uint32_t UInt32;
enum { kIOReturnSuccess = 0, kIOReturnNotFound = -1, kIORegistryIterateRecursively = 1 };
struct OSObject { int refs = 1; static int live; OSObject() { live++; } virtual ~OSObject() { live--; } void retain() { refs++; } void release() { if (!--refs) delete this; } };
int OSObject::live = 0;
struct OSNumber : OSObject { uint32_t v; static OSNumber *withNumber(unsigned long long n, int) { auto *o = new OSNumber; o->v = (uint32_t)n; return o; } uint32_t unsigned32BitValue() { return v; } };
#define OSDynamicCast(T, o) dynamic_cast<T *>(o)
struct IORegistryPlane {};
struct IORegistryEntry : OSObject {
    std::string path; bool acpi = true; static IORegistryPlane *plane;
    static const IORegistryPlane *getPlane(const char *n) { return strcmp(n, "IOACPIPlane") ? nullptr : plane; }
    const char *getLocation(const IORegistryPlane *) { static std::string l; auto i = path.rfind('@'); if (i == std::string::npos || path.find('/', i) != std::string::npos) return nullptr; l = path.substr(i + 1); return l.c_str(); }
    bool getPath(char *b, int *n, const IORegistryPlane *) { std::string p = "IOACPIPlane:" + path; if ((int)p.size() >= *n) return false; strcpy(b, p.c_str()); return true; }
    IORegistryEntry *metaCast(const char *c) { return acpi && !strcmp(c, "IOACPIPlatformDevice") ? this : nullptr; }
};
static IORegistryPlane gPlane; IORegistryPlane *IORegistryEntry::plane = &gPlane;
struct IOACPIPlatformDevice : IORegistryEntry {
    bool mxds = false, mxdm = false, fails = false; uint32_t side = 1, fw = 3; int stuck = 0; std::vector<uint32_t> asked, askedMode;
    IOReturn validateObject(const char *n) { return (!strcmp(n, "MXDS") && mxds) || (!strcmp(n, "MXDM") && mxdm) ? kIOReturnSuccess : kIOReturnNotFound; }
    IOReturn evaluateObject(const char *n, OSObject **r, OSObject **p, int c) {
        const uint32_t a = c == 1 ? ((OSNumber *)p[0])->v : ~0u; if (fails) return kIOReturnNotFound;
        if (!strcmp(n, "MXDM")) { askedMode.push_back(a); *r = OSNumber::withNumber(fw, 32); return 0; }
        asked.push_back(a);
        if ((a & 0xf) == 1) { if (!stuck) side = a & 0x10 ? 2 : 1; else if (stuck > 0) stuck--; *r = OSNumber::withNumber(1, 32); }
        else *r = OSNumber::withNumber(side, 32);
        return 0;
    }
};
static std::vector<IOACPIPlatformDevice *> gTree;
struct IORegistryIterator : OSObject { size_t i = 0; static IORegistryIterator *iterateOver(const IORegistryPlane *, int) { return new IORegistryIterator; } IORegistryEntry *getNextObject() { return i < gTree.size() ? gTree[i++] : nullptr; } };
static int gSlept = 0; static void IOSleep(uint32_t ms) { gSlept += ms; }
#include "xifb_mux_acpi.h"

static IOACPIPlatformDevice *add(const char *path, bool mxds, bool mxdm) { auto *d = new IOACPIPlatformDevice; d->path = path; d->mxds = mxds; d->mxdm = mxdm; gTree.push_back(d); return d; }
static void clear() { for (auto *d : gTree) d->release(); gTree.clear(); gSlept = 0; }
static int bad = 0;
static void end(const char *w, bool ok) { printf("%s: %s\n", ok ? "ok" : "FAIL", w); bad += !ok; clear(); }
static const char *const kOurs = "IOACPIPlane:/_SB/PC00/GFX0@20000";

int main()
{
    // a hybrid laptop: a stub of MXDS on the GPU itself, the real one on its panel, an external output beside it
    auto laptop = [] { add("/_SB/PC00/GFX0@20000", false, false); add("/_SB/PC00/GFX0@20000/LCD@400", false, false); add("/_SB/PC00/PEG1@10000/PEGP@0", true, false);
        add("/_SB/PC00/PEG1@10000/PEGP@0/HDM0@8000a330", true, true); return add("/_SB/PC00/PEG1@10000/PEGP@0/LCD0@8000a450", true, true); };
    { auto *l = laptop(); XifbMuxAcpi a; bool c = a.find(kOurs) && a.dev == l && a.side() == 1 && a.mode() == 3 && strstr(a.path, "LCD0"); a.dev->release(); end("takes the discrete GPU's panel, not the stub nor the external output", c); }
    { laptop(); add("/_SB/PC00/GFX0@20000/LCD1@410", true, true); XifbMuxAcpi a; bool c = a.find(kOurs) && strstr(a.path, "PEGP"); if (a.dev) a.dev->release(); end("the integrated GPU's own panel does not count", c); }
    { laptop(); add("/_SB/PC00/PEG0@60000/PEGP@0/LCD0@8000a450", true, true); XifbMuxAcpi a; bool c = !a.find(kOurs) && !a.dev && strstr(a.why, "more"); end("two of them: refused", c); }
    { add("/_SB/PCI0/PEG0@10000/PEGP@0/LCD@110400", true, false)->side = 1; XifbMuxAcpi a; bool c = !a.find(kOurs) && gTree[0]->asked.empty(); end("the older MXDS without MXDM: refused and never called", c); }
    { laptop()->acpi = false; XifbMuxAcpi a; end("not an ACPI device", !a.find(kOurs)); }
    { XifbMuxAcpi a; end("empty tree", !a.find(kOurs) && !a.dev); }
    { IORegistryEntry::plane = nullptr; XifbMuxAcpi a; bool c = !a.find(kOurs); IORegistryEntry::plane = &gPlane; end("no ACPI tree", c); }
    { laptop(); XifbMuxAcpi a; bool c = a.find(nullptr); if (a.dev) a.dev->release(); end("our own path unknown", c); }
    { auto *l = laptop(); XifbMuxAcpi a; a.find(kOurs); bool c = a.turn(2) && l->side == 2 && l->asked[0] == 0x11; l->asked.clear(); c &= a.turn(1) && l->side == 1 && l->asked[0] == 0x01; a.dev->release(); end("0x11 to the discrete GPU, 0x01 back", c); }
    { auto *l = laptop(); l->stuck = -1; XifbMuxAcpi a; a.find(kOurs); bool c = !a.turn(2) && gSlept <= 500; a.dev->release(); end("a mux that does not move: given up after half a second", c); }
    { auto *l = laptop(); XifbMuxAcpi a; a.find(kOurs); bool c = true; for (uint32_t v : { 0u, 3u, 0x80000002u }) { l->side = v; c &= !a.side(); } for (uint32_t v : { 0u, 5u, 0xffffffffu }) { l->fw = v; c &= !a.mode(); } a.dev->release(); end("answers out of range count as unknown", c); }
    { auto *l = laptop(); l->fails = true; XifbMuxAcpi a; a.find(kOurs); bool c = !a.side() && !a.mode() && !a.turn(2); a.dev->release(); end("methods that fail", c); }
    { auto *l = laptop(); XifbMuxAcpi a; a.find(kOurs); a.mode(); a.turn(2); a.turn(1); a.mode(); bool c = l->askedMode.size() == 2; for (uint32_t v : l->askedMode) c &= v == 0; a.dev->release(); end("the firmware setting is only read", c); }
    { const int n = OSObject::live; bool c = n == 0; end("nothing left behind", c); }
    if (bad) printf("FAIL: %d\n", bad); else printf("all ok\n");
    return bad != 0;
}
