// Backlight of a panel that takes its level over the eDP AUX channel instead of a PWM (most OLED ones). Two ways, as in i915
// (intel_dp_aux_backlight.c, drm_dp_helper.c): Intel's own, in nits (DPCD 0x340), and VESA's (0x701, 0x702, 0x720). Many panels claim
// both and only obey Intel's, so that one goes first. Worked out and first written for XeGfx by @itspavankumar on a Samsung OLED (issue 13).
// No register access of its own: A gives rd(address, byte), wr(address, bytes, count 1-4) and ms(wait), so a test can stand in for the panel.
#ifndef XIFB_AUXBL_H
#define XIFB_AUXBL_H
#include <stdint.h>

// Highest full-screen luminance in the EDID's HDR static metadata (CTA-861: 50 * 2^(code/32) nits), 0 without one. The frame average goes
// before the peak: above it the Samsung panel dims by itself.
static inline uint32_t xifbEdidNits(const uint8_t *e, int len)
{
    static const uint8_t frac[32] = { 0, 1, 2, 3, 5, 6, 7, 8, 9, 11, 12, 13, 15, 16, 18, 19, 21, 22, 24, 25, 27, 29, 31, 32, 34, 36, 38, 40, 42, 44, 46, 48 };
    for (int b = 128; b + 128 <= len; b += 128) {
        const uint8_t *x = e + b; if (x[0] != 2 || x[2] < 4 || x[2] > 127) continue;
        for (int i = 4; i < x[2]; i += 1 + (x[i] & 31)) {
            const int n = x[i] & 31; if (i + 1 + n > x[2]) break;
            if (x[i] >> 5 != 7 || n < 4 || x[i + 1] != 6) continue;
            const uint8_t cv = n >= 5 && x[i + 5] ? x[i + 5] : x[i + 4]; if (!cv) return 0;
            return (50u + frac[cv & 31]) << (cv >> 5);
        }
    }
    return 0;
}

struct XifbAuxBl {
    enum { NONE, NITS, VESA };
    uint8_t kind = NONE, caps[4] = {}, vesa[3] = {};     // caps 0x340-0x343; vesa 0x701, 0x702, 0x724
    bool two = false, gate = false;                      // VESA: two level bytes; the enable bit is the panel's own
    uint32_t max = 0, min = 0, level = 0, edid = 0, sets = 0, errs = 0;

    template <class A> static bool put(A &a, uint32_t r, uint32_t v) { const uint8_t b = (uint8_t)v; return a.wr(r, &b, 1); }
    // some panels only show 0x340 to a source that says it is Intel, and forget it with their power
    template <class A> static bool hello(A &a) {
        static const uint8_t oui[3] = { 0x00, 0xaa, 0x01 }; uint8_t v = 0; bool same = true;
        if (a.rd(0x340, &v) && v) return true;
        for (int i = 0; i < 3; i++) same &= a.rd(0x300 + i, &v) && v == oui[i];
        if (!same && !a.wr(0x300, oui, 3)) for (int i = 0; i < 3; i++) put(a, 0x300 + i, oui[i]);
        for (int i = 0; i < 20; i++) { if (a.rd(0x340, &v) && v) return true; a.ms(10); }
        return false;
    }
    // reads only, but for the hello; true when the panel takes its level this way. The level starts as the panel has it
    template <class A> bool probe(A &a, const uint8_t *e, int elen) {
        kind = NONE; edid = xifbEdidNits(e, elen);
        bool nits = false;
        if (hello(a)) {
            for (int i = 0; i < 4; i++) { caps[i] = 0; a.rd(0x340 + i, &caps[i]); }
            nits = caps[0] && (caps[1] & 0x10) && (caps[2] & 0x01);
        }
        for (int i = 0; i < 3; i++) { static const uint16_t r[3] = { 0x701, 0x702, 0x724 }; vesa[i] = 0; if (!a.rd(r[i], &vesa[i])) vesa[i] = 0; }
        uint8_t c = 0, lo = 0, hi = 0;
        // without the EDID's range nits are a guess: only when VESA's way is not there either
        if (nits && (edid || !(vesa[1] & 2))) {
            kind = NITS; max = edid >= 100 && edid <= 2000 ? edid : 400; min = 10; level = max < 250 ? max : 250;
            if (a.rd(0x344, &c) && (c & 0x10) && a.rd(0x354, &lo) && a.rd(0x355, &hi) && (hi << 8 | lo)) level = (uint32_t)(hi << 8 | lo);
        } else if (vesa[1] & 2) {                                      // 0x702 bit 1: level over AUX; bit 2: it has two bytes
            const unsigned bits = vesa[2] & 31; two = vesa[1] & 4; gate = vesa[0] & 4;
            kind = VESA; max = !two ? 255 : bits >= 8 && bits <= 16 ? (1u << bits) - 1 : 65535; min = max * 13 / 255; level = max;
            if (a.rd(0x721, &c) && (c & 3) == 2 && a.rd(0x722, &hi) && (!two || a.rd(0x723, &lo)) && (hi | lo)) level = two ? (uint32_t)(hi << 8 | lo) : hi;
        }
        if (level > max) level = max;
        return kind != NONE;
    }
    // the panel must have power and the channel must be awake for these three
    template <class A> bool set(A &a, uint32_t v) {
        if (v > max) v = max;
        bool ok;
        if (kind == NITS) {
            const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), 0, 0 };        // then the delay and the steps: at once
            ok = a.wr(0x354, b, 4) || (a.wr(0x354, b, 1) && a.wr(0x355, b + 1, 1));
        } else if (kind == VESA) {
            const uint8_t b[2] = { (uint8_t)(two ? v >> 8 : v), (uint8_t)v };
            ok = a.wr(0x722, b, two ? 2 : 1) || (two && a.wr(0x722, b, 1) && a.wr(0x723, b + 1, 1));
            if (gate && !v != !level) ok &= lamp(a, v);
        } else return false;
        level = v; sets++; if (!ok) errs++;
        return ok;
    }
    // everything a panel that lost its power has to be told again
    template <class A> bool on(A &a, uint32_t v) {
        bool ok = true;
        if (kind == NITS) {
            ok = hello(a);
            const uint8_t r[4] = { 0, 0, (uint8_t)max, (uint8_t)(max >> 8) }; ok &= a.wr(0x34a, r, 4);      // the range to use
            uint8_t c = 0; const bool had = a.rd(0x344, &c); if (!had || !(c & 0x10)) ok &= put(a, 0x344, c | 0x10);
        } else if (kind == VESA) ok = put(a, 0x721, 2);
        else return false;
        ok &= set(a, v);
        if (kind == VESA && gate) ok &= lamp(a, v);
        if (!ok) errs++;
        return ok;
    }
    template <class A> static bool lamp(A &a, uint32_t v) { uint8_t c = 0; a.rd(0x720, &c); return put(a, 0x720, v ? c | 1 : c & ~1); }
};
#endif
