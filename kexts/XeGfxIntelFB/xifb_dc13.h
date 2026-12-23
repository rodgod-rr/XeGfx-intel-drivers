// Display version 13 (Alder/Raptor Lake-P, U, H, N): the display core down for system sleep and up again (XIFB_PW_DC9).
// i915's order: icl_display_core_uninit() + bxt_enable_dc9() on the way down, bxt_disable_dc9() + icl_display_core_init()
// on the way up, with the wells of xelpd_power_wells_main. Apart from the kext so that tests/dc13.cpp can run it against a
// model of the wells. H gives rd(reg), wr(reg, value), us(microseconds).
//
// What differs from display 12: four DBUF slices instead of two; one well for each pipe (PW_A to PW_D) above PW_1 and
// PW_2, taken down last first and up first to last, each waited for; and three settings i915 makes for this display.
// NOT TRIED ON HARDWARE by the author, who has a display 12 machine.
#ifndef XIFB_DC13_H
#define XIFB_DC13_H
#include <stdint.h>

// what pipe A, its transcoder and the display core hold besides kPnlRegs in intelfb.cpp. Settings only: no status, no
// command registers, nothing that starts the pipe, the plane or the cursor.
static constexpr uint32_t kXifbDc13Core[] = {                       // before the DBUF comes up
    0x42080, 0x45000, 0x45004,                                      // CHICKEN_PAR1_1, DISP_ARB_CTL 1 and 2
    0x45130, 0x45134, 0x45140, 0x45144,                             // BW_BUDDY control and page mask
    0x46430, 0x46434, 0x46530, 0x46538, 0x4653c, 0x46540,           // CHICKEN_DCPR 1 and 2, CLKGATE_DIS 0, 3, 4, 5
    0x4438c,                                                        // MBUS_CTL
};
static constexpr uint32_t kXifbDc13Pipe[] = {                       // with the pipe's other registers, before it runs
    0x420c0, 0x46520, 0x4654c, 0x45270,                             // CHICKEN_TRANS_A, CLKGATE_DIS_PSL_A and _EXT_A, WM_LINETIME_A
    0x60404, 0x6007c, 0x60420, 0x60424, 0x60428,                    // DDI_FUNC_CTL2, SET_CONTEXT_LATENCY, VRR control, vmax, vmaxshift
    0x7002c, 0x70028, 0x70038, 0x7003c,                             // PIPE_MISC2, PIPE_ARB_CTL, PIPE_CHICKEN, MBUS_DBOX_CTL
    0x4a480, 0x49028,                                               // GAMMA_MODE, CSC_MODE (the tables: colourWrite())
    0x68180, 0x68188, 0x68194, 0x68170, 0x68174,                    // the scaler; its size, last, arms it
};
#define XIFB_DC13_N(a) (sizeof(a) / sizeof((a)[0]))

struct XifbDc13 {
    uint32_t w1, w2, a1, a2, d1, d2, cdctl, cdpll, phy, imr, ier, db[4], core[XIFB_DC13_N(kXifbDc13Core)], pipe[XIFB_DC13_N(kXifbDc13Pipe)];
    uint32_t err, lost, after[4]; bool on;
};
// err: 1 DBUF still on, 2 CDCLK PLL still locked, 4 a pipe's well or PW_2 still on, 8 PW_1 still on, 0x10 a well did not
// come back, 0x20 CDCLK PLL not locked, 0x40 DBUF not back, 0x80 fuses not distributed, 0x200 port A's PHY lost its setup,
// 0x1000 refused: another pipe runs, 0x2000 refused: colour tables only the firmware knows

static constexpr uint32_t kXifbDc13Dbuf[4] = { 0x45008, 0x44fe8, 0x44300, 0x44304 };
static constexpr uint8_t kXifbDc13Well[6] = { 0, 1, 5, 6, 7, 8 };   // PW_1, PW_2, PW_A, PW_B, PW_C, PW_D: index in PWR_WELL_CTL
static constexpr uint32_t kXifbReq = 0xAAAAAAAAu;                   // request bits; the state bit is the one below

template <class H> static bool xifbDc13Wait(H &h, uint32_t reg, uint32_t mask, uint32_t want, uint32_t us) {
    for (uint32_t t = 0;; t += 10) { if ((h.rd(reg) & mask) == want) return true; if (t >= us) return false; h.us(10); }
}
template <class H> static bool xifbDc13Slice(H &h, uint32_t reg, bool on) {
    h.wr(reg, on ? h.rd(reg) | (1u << 31) : h.rd(reg) & ~(1u << 31)); (void)h.rd(reg);
    return xifbDc13Wait(h, reg, 1u << 30, on ? 1u << 30 : 0, 100);
}
// The panel is already down. colours: the pipe's tables will be written again after waking. False: nothing was touched.
template <class H> static bool xifbDc13Down(H &h, XifbDc13 &d, bool colours) {
    d.err = d.lost = 0; d.on = false;
    static const uint32_t trans[3] = { 0x71008, 0x72008, 0x73008 };
    d.w1 = h.rd(0x45400); d.w2 = h.rd(0x45404);
    for (unsigned i = 0; i < 3; i++)                                 // TRANSCONF B to D, only where the well is on
        if ((d.w2 & (1u << 2 * kXifbDc13Well[3 + i])) && (h.rd(trans[i]) & (3u << 30))) { d.err = 0x1000; return false; }
    if (!colours && (h.rd(0x4a480) & (3u << 30))) { d.err = 0x2000; return false; }
    d.a1 = h.rd(0x45440); d.a2 = h.rd(0x45444); d.d1 = h.rd(0x45450); d.d2 = h.rd(0x45454);
    d.cdctl = h.rd(0x46000); d.cdpll = h.rd(0x46070); d.phy = h.rd(0x162100);
    d.imr = h.rd(0x44404); d.ier = h.rd(0x4440c);
    for (unsigned i = 0; i < 4; i++) d.db[i] = h.rd(kXifbDc13Dbuf[i]);
    for (unsigned i = 0; i < XIFB_DC13_N(kXifbDc13Core); i++) d.core[i] = h.rd(kXifbDc13Core[i]);
    for (unsigned i = 0; i < XIFB_DC13_N(kXifbDc13Pipe); i++) d.pipe[i] = h.rd(kXifbDc13Pipe[i]);
    h.wr(0x4421c, ~0u);                                              // Wa_14011503030: display errors are not fatal
    h.wr(0x44404, ~0u); h.wr(0x4440c, 0); h.wr(0x44408, ~0u);        // pipe A interrupts, which go with PW_A (xg_vblank.c)
    for (int i = 3; i >= 0; i--) if (!xifbDc13Slice(h, kXifbDc13Dbuf[i], false)) d.err |= 1;
    d.after[3] = h.rd(kXifbDc13Dbuf[0]);                             // read while its well is on
    h.wr(0x46070, h.rd(0x46070) & ~(1u << 31));
    if (!xifbDc13Wait(h, 0x46070, 1u << 30, 0, 1000)) d.err |= 2;
    static const uint32_t io[4] = { 0x45444, 0x45440, 0x45454, 0x45450 };   // AUX and DDI IO wells, driver and firmware
    for (uint32_t r : io) h.wr(r, h.rd(r) & ~kXifbReq);
    h.us(100);
    for (int i = 5; i >= 0; i--) {
        const uint32_t req = 2u << (2 * kXifbDc13Well[i]), st = req >> 1;
        h.wr(0x45404, h.rd(0x45404) & ~req); h.wr(0x45400, h.rd(0x45400) & ~req);
        if (!xifbDc13Wait(h, 0x45404, st, 0, 1000)) d.err |= i ? 4 : 8;
    }
    h.wr(0x45504, (h.rd(0x45504) & ~3u) | 8u);                       // DC9
    d.after[0] = h.rd(0x45404); d.after[1] = h.rd(0x45504); d.after[2] = h.rd(0x46070);
    d.on = true;
    return true;
}
template <class H> static void xifbDc13Put(H &h, XifbDc13 &d, const uint32_t *reg, const uint32_t *val, unsigned n) {
    for (unsigned i = 0; i < n; i++) if (h.rd(reg[i]) != val[i]) { d.lost++; h.wr(reg[i], val[i]); }
}
template <class H> static void xifbDc13Up(H &h, XifbDc13 &d) {
    if (!d.on) return;
    h.wr(0x45504, h.rd(0x45504) & ~0xbu);                            // DC9 off, no other DC state
    h.wr(0x46430, h.rd(0x46430) | (1u << 15));                       // Wa_16013190616, before PW_1
    if (!xifbDc13Wait(h, 0x42000, 1u << 27, 1u << 27, 1000)) d.err |= 0x80;   // PG0's fuses
    for (unsigned i = 0; i < 6; i++) {
        const uint32_t req = 2u << (2 * kXifbDc13Well[i]), st = req >> 1, fuse = 1u << (26 - kXifbDc13Well[i]);
        if (!((d.w1 | d.w2) & req)) continue;
        h.wr(0x45404, h.rd(0x45404) | req);                          // the driver's, as i915 takes over the firmware's
        if (!xifbDc13Wait(h, 0x45404, st, st, 20000)) d.err |= 0x10;
        if (!xifbDc13Wait(h, 0x42000, fuse, fuse, 1000)) d.err |= 0x80;
        if (d.w1 & req) h.wr(0x45400, h.rd(0x45400) | req);
        if (!(d.w2 & req)) h.wr(0x45404, h.rd(0x45404) & ~req);
    }
    h.wr(0x4421c, ~0u);
    h.wr(0x44408, ~0u); h.wr(0x4440c, d.ier); h.wr(0x44404, d.imr);
    if ((d.phy ^ h.rd(0x162100)) & (1u << 31)) d.err |= 0x200;       // PORT_COMP_DW0_A, COMP_INIT
    if (d.cdpll & (1u << 31)) {
        h.wr(0x46070, d.cdpll & ~(3u << 30)); h.wr(0x46070, (d.cdpll & ~(1u << 30)) | (1u << 31));
        if (!xifbDc13Wait(h, 0x46070, 1u << 30, 1u << 30, 1000)) d.err |= 0x20;
    }
    h.wr(0x46000, d.cdctl);
    xifbDc13Put(h, d, kXifbDc13Core, d.core, XIFB_DC13_N(kXifbDc13Core));
    h.wr(0x46430, h.rd(0x46430) | (1u << 15));                       // stays set, as i915 leaves it
    for (unsigned i = 0; i < 4; i++) {                               // a slice that was off keeps its settings too
        h.wr(kXifbDc13Dbuf[i], d.db[i] & ~(3u << 30));
        if ((d.db[i] & (1u << 31)) && !xifbDc13Slice(h, kXifbDc13Dbuf[i], true)) d.err |= 0x40;
    }
    h.wr(0x45440, h.rd(0x45440) | (d.a1 & kXifbReq)); h.wr(0x45444, h.rd(0x45444) | (d.a2 & kXifbReq));
    h.wr(0x45450, h.rd(0x45450) | (d.d1 & kXifbReq)); h.wr(0x45454, h.rd(0x45454) | (d.d2 & kXifbReq));
    d.on = false;
}
// from panelUp(), where the timings go back
template <class H> static void xifbDc13Pipe(H &h, XifbDc13 &d) { xifbDc13Put(h, d, kXifbDc13Pipe, d.pipe, XIFB_DC13_N(kXifbDc13Pipe)); }
#endif
