// The display mux itself, through the ACPI methods NVIDIA defines for hybrid laptops: on the discrete GPU's internal panel,
// MXDS(0) says where the mux points (1 integrated, 2 discrete) and MXDS(1 | side << 4) moves it; MXDM(0) says the mode the
// firmware is set to. MXDM with any other argument changes that firmware setting: it is never called that way here.
//
// Older laptops have an MXDS with another meaning (1: "to the GPU this method belongs to", the opposite side) and no MXDM,
// so both are required. No fixed path: every internal panel in the ACPI tree is looked at, and more than one is refused.
#ifndef XIFB_MUX_ACPI_H
#define XIFB_MUX_ACPI_H
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <IOKit/IORegistryEntry.h>
#include "xifb_mux.h"

struct XifbMuxAcpi {
    IOACPIPlatformDevice *dev = nullptr; char path[96] = {}; const char *why = "not looked for yet";
    volatile int lastSide = 0, lastMode = 0;
    // ours: the ACPI path of the integrated GPU, whose own panel is not the one
    bool find(const char *ours) {
        if (dev) return true;
        const IORegistryPlane *pl = IORegistryEntry::getPlane("IOACPIPlane");
        IORegistryIterator *it = pl ? IORegistryIterator::iterateOver(pl, kIORegistryIterateRecursively) : nullptr;
        if (!it) { why = "no ACPI tree"; return false; }
        const size_t n = ours ? strlen(ours) : 0; unsigned found = 0;
        while (IORegistryEntry *e = it->getNextObject()) {
            const char *loc = e->getLocation(pl);
            if (!loc || !xifbMuxInternal((uint32_t)strtoul(loc, nullptr, 16))) continue;
            // by name: this kext does not link against IOACPIFamily
            IOACPIPlatformDevice *d = e->metaCast("IOACPIPlatformDevice") ? (IOACPIPlatformDevice *)e : nullptr;
            if (!d || d->validateObject("MXDS") != kIOReturnSuccess || d->validateObject("MXDM") != kIOReturnSuccess) continue;
            char p[sizeof path]; int len = sizeof p;
            if (!e->getPath(p, &len, pl) || (n && !strncmp(p, ours, n) && p[n] == '/')) continue;
            if (found++) continue;
            d->retain(); dev = d; strlcpy(path, p, sizeof path);
        }
        it->release();
        if (found == 1) return true;
        if (dev) { dev->release(); dev = nullptr; path[0] = 0; }
        why = found ? "more than one mux in ACPI" : "no mux in ACPI";
        return false;
    }
    bool call(const char *method, uint32_t arg, uint32_t *v) {
        OSNumber *a = dev ? OSNumber::withNumber(arg, 32) : nullptr; if (!a) return false;
        OSObject *p[1] = { a }, *res = nullptr;
        const IOReturn r = dev->evaluateObject(method, &res, p, 1);
        OSNumber *num = OSDynamicCast(OSNumber, res); const bool ok = r == kIOReturnSuccess && num;
        if (ok) *v = num->unsigned32BitValue();
        if (res) res->release();
        a->release();
        return ok;
    }
    int side() { uint32_t v = 0; return lastSide = call("MXDS", 0, &v) && (v == XIFB_MUX_IGPU || v == XIFB_MUX_DGPU) ? (int)v : 0; }
    int mode() { uint32_t v = 0; return lastMode = call("MXDM", 0, &v) && v >= 1 && v <= 4 ? (int)v : 0; }
    bool order(int to) { uint32_t v = 0; return call("MXDS", to == XIFB_MUX_DGPU ? 0x11 : 0x01, &v); }
    // moves it and waits until it reads back: at most 500 ms
    bool turn(int to) {
        if (!order(to)) return false;
        for (int i = 0; i < 50; i++) { if (side() == to) return true; IOSleep(10); }
        return false;
    }
};
#endif
