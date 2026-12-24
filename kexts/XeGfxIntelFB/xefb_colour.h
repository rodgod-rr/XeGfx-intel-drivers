// xefb_colour.h - number formats of pipe A's colour stages (display 11 to 13: linearization, matrix, gamma).
// Input is what IOAcceleratorFamily2 keeps in a display transaction: IEEE single floats, handled here as their bits so
// that no floating point runs in the kernel. Pure: no registers, no locks (tools/test_xefb_colour.c runs it on the host).
#ifndef XEFB_COLOUR_H
#define XEFB_COLOUR_H
#include <stdint.h>

#define XEFB_LUT_MAX 1025u
#define XEFB_COL_PRE    1u      // linearization table present
#define XEFB_COL_POST   2u      // gamma table present
#define XEFB_COL_CSC    4u      // the matrix is not the identity
// "xgPipeColour" argument, filled by XeGfxAccel. m: three rows of r, g, b, offset. Tables: r, g, b per entry.
struct xefb_colour {
    uint32_t flags, preN, postN, m[12];
    uint32_t pre[XEFB_LUT_MAX][3], post[XEFB_LUT_MAX][3];
};

// the float in bits f, as a fixed-point number with `frac` fraction bits, rounded; saturates at +-2^40
static inline int64_t xefb_fix(uint32_t f, int frac)
{
    const int e = (int)((f >> 23) & 255), s = e - 150 + frac;
    if (!e) return 0;
    const int64_t big = 1ll << 40, m = (int64_t)((f & 0x7fffffu) | 0x800000u);
    int64_t v = e == 255 || s > 16 ? big : s >= 0 ? m << s : s < -25 ? 0 : (m + (1ll << (-s - 1))) >> -s;
    return f >> 31 ? -v : v;
}
static inline uint32_t xefb_unit(uint32_t f, int frac)      // clamped to 0..1.0
{
    const int64_t v = xefb_fix(f, frac), one = 1ll << frac;
    return v < 0 ? 0 : v > one ? (uint32_t)one : (uint32_t)v;
}
// matrix coefficient: sign, 3 bits of exponent, 9 of mantissa (i915 ilk_csc_convert_ctm)
static inline uint32_t xefb_csc_coeff(uint32_t f)
{
    static const struct { uint32_t below, exp; int frac; } r[5] = {     // below: in 1/65536
        { 0x2000, 3, 12 }, { 0x4000, 2, 11 }, { 0x8000, 1, 10 }, { 0x10000, 0, 9 }, { 0x20000, 7, 8 } };
    const uint32_t a = f & 0x7fffffffu, sign = f >> 31 ? 0x8000u : 0;
    const int64_t w = xefb_fix(a, 16);
    uint32_t exp = 6; int frac = 7;
    for (int i = 0; i < 5; i++) if (w < r[i].below) { exp = r[i].exp; frac = r[i].frac; break; }
    int64_t v = xefb_fix(a, frac + 3) + 4;
    if (v > 0xfff) v = 0xfff;
    v &= 0xff8;
    return v ? sign | exp << 12 | (uint32_t)v : 0;
}
static inline uint32_t xefb_csc_off(uint32_t f) { return (uint32_t)xefb_fix(f, 12) & 0x1fffu; }
// entry i of n of a table of tn entries, both spread over 0..1.0, between its two neighbours; 16 fraction bits
static inline uint32_t xefb_lut_at(const uint32_t (*t)[3], uint32_t tn, unsigned c, uint32_t i, uint32_t n)
{
    if (tn < 2 || n < 2) return tn ? xefb_unit(t[0][c], 16) : 0;
    const uint64_t p = (uint64_t)i * (tn - 1); const uint32_t d = n - 1, k = (uint32_t)(p / d), r = (uint32_t)(p % d);
    const uint32_t a = xefb_unit(t[k][c], 16);
    if (!r) return a;
    const int64_t b = xefb_unit(t[k + 1][c], 16);
    return (uint32_t)(a + ((b - (int64_t)a) * r + (b >= a ? d / 2 : -(int64_t)(d / 2))) / d);
}
// entries of the linearization table for 0..1.0 (i915 degamma_lut_size): two more follow, for input above 1.0
static inline uint32_t xefb_pre_entries(int display13) { return display13 ? 129u : 33u; }
static inline uint32_t xefb_lut10(const uint32_t (*t)[3], uint32_t tn, uint32_t i)   // PREC_PAL_DATA, 10 bits a channel
{
    uint32_t w = 0;
    for (unsigned c = 0; c < 3; c++) w = w << 10 | (uint32_t)(((uint64_t)xefb_lut_at(t, tn, c, i, 1024) * 1023 + 32768) >> 16);
    return w;
}
static inline int xefb_csc_identity(const uint32_t *m)
{
    for (int i = 0; i < 12; i++) if (i % 5 ? (m[i] & 0x7fffffffu) != 0 : m[i] != 0x3f800000u) return 0;
    return 1;
}
#endif
