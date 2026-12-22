// The display core clock's faster steps on display 12 with a combo PHY (i915 icl_cdclk_table, tgl_calc_voltage_level):
// PLL ratio over the reference clock, halved; the second divider stays at 1. Pure: g15/teste_cdclk.cpp runs it on the host.
#ifndef XIFB_CDCLK_H
#define XIFB_CDCLK_H
#include <stdint.h>
struct XifbCdclk { uint32_t khz, ratio, level; };       // ratio 0: no step reaches it
// DSSM (0x51004) bits 31:29
static inline uint32_t xifbCdclkRef(uint32_t dssm) { return dssm >> 29 == 0 ? 24000 : dssm >> 29 == 1 ? 19200 : dssm >> 29 == 2 ? 38400 : 0; }
static inline XifbCdclk xifbCdclkFor(uint32_t ref, uint32_t need)
{
    static const uint8_t r[3][3] = { { 26, 46, 54 }, { 32, 58, 68 }, { 16, 29, 34 } };
    XifbCdclk c = { 0, 0, 0 };
    const int k = ref == 24000 ? 0 : ref == 19200 ? 1 : ref == 38400 ? 2 : -1;
    for (int i = 0; k >= 0 && i < 3; i++)
        if (ref * r[k][i] / 2 >= need) { c.khz = ref * r[k][i] / 2; c.ratio = r[k][i]; c.level = i ? (uint32_t)i + 1 : 0; return c; }
    return c;
}
static inline uint32_t xifbCdclkDecimal(uint32_t khz) { return (khz - 1000 + 250) / 500; }   // CDCLK_CTL bits 10:0
// what a desktop of w x h needs on a panel of W x H lit by a pixel clock of `khz`: two pixels a clock (intel_pixel_rate_to_cdclk)
static inline uint32_t xifbPixelRate(uint32_t khz, uint32_t w, uint32_t h, uint32_t W, uint32_t H)
{
    return w <= W && h <= H ? khz : (uint32_t)(((uint64_t)khz * w * h + (uint64_t)W * H - 1) / ((uint64_t)W * H));
}
#endif
