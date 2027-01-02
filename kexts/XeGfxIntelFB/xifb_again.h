// SPDX-License-Identifier: MIT
// For a panel whose link does not train once it was off, with the port, the PLL and the PHY reading as they did with the picture on (issue 60):
// what i915 does every time it starts a link and the driver leaves out, and what the panel itself had been told. Only for the tries after the first one,
// so a panel that trains never gets here.
#pragma once
#include <stdint.h>
#include "xifb_why.h"

// Port A's lanes take their levels when training enable (TX_DW5 31) goes from off to on; the registers keep the numbers either way, so reading them
// does not tell. i915 icl_combo_phy_set_signal_levels(), with the firmware's numbers in place of its table. lit: as they were with the picture on.
// The registers of all lanes at once (1626xxh) are written only, never read
template <class H> static void xifbLanesAgain(H &h, const XifbWhy &lit) {
    auto was = [&](unsigned l, unsigned i) { return lit.held && lit.lane[l][i] && lit.lane[l][i] != ~0u ? lit.lane[l][i] : h.rd(xifbWhyLaneReg(l, i)); };   // i: kXifbWhyLane
    h.wr(0x162604, was(0, 0) | 1u << 26);                            // PCS_DW1: common keeper, for DisplayPort
    h.wr(0x162014, h.rd(0x162014) | 3u);                             // CL_DW5: suspend clock
    h.wr(0x162694, h.rd(0x162894) & ~(1u << 31));                    // TX_DW5: training enable off
    for (unsigned l = 0; l < 4; l++) { h.wr(xifbWhyLaneReg(l, 1), was(l, 1)); h.wr(xifbWhyLaneReg(l, 2), was(l, 2)); h.wr(xifbWhyLaneReg(l, 5), was(l, 5)); }   // TX_DW2, 4, 7
    h.wr(0x162694, was(0, 3) | 1u << 31);
}

// Who drives the panel: Intel's number, which i915 gives every built-in panel as soon as it is awake (intel_dp_init_source_oui). True if it was not there
template <class H> static bool xifbSourceName(H &h) {
    static constexpr uint8_t intel[3] = { 0x00, 0xaa, 0x01 }; uint8_t now[16] = {};
    if (!h.dpcdGet(0x300, now, 16) || (now[0] == intel[0] && now[1] == intel[1] && now[2] == intel[2])) return false;
    h.dpcdPut(0x300, intel, 3); return true;
}

// The panel's own registers, 16 at a time, with the picture on: what it can do, the link's settings, what the source told it, eDP, and the later
// copy of what it can do. Those marked are given back where they differ; the others are only named in the log
static constexpr struct { uint16_t at; bool back; } kXifbSinkKept[] = {
    { 0x000, false }, { 0x010, false }, { 0x100, true }, { 0x110, true }, { 0x120, true }, { 0x130, true }, { 0x140, true }, { 0x150, true }, { 0x160, true },
    { 0x300, true }, { 0x310, true }, { 0x320, true }, { 0x330, true }, { 0x700, false }, { 0x720, false }, { 0x2200, false },
};
#define XIFB_KEPT_N (sizeof kXifbSinkKept / sizeof kXifbSinkKept[0])
struct XifbSinkKept { uint8_t v[XIFB_KEPT_N][16]; uint32_t heard; bool held; };
// the link's own settings (100h to 108h) and the entry of its rates (115h) are set up by every try
static inline bool xifbSinkOurs(uint32_t a) { return a <= 0x108 || a == 0x115; }

template <class H> static void xifbSinkKeep(H &h, XifbSinkKept &k) {
    k.heard = 0;
    for (unsigned i = 0; i < XIFB_KEPT_N; i++) if (h.dpcdGet(kXifbSinkKept[i].at, k.v[i], 16)) k.heard |= 1u << i; else if (!i) return;
    k.held = true;
}
// says what differs, 12 to a line and 4 lines at most, and with back gives it back. Returns how many were given back. H as in xifb_why.h
template <class H> static unsigned xifbSinkGive(H &h, const XifbSinkKept &k, bool back) {
    char b[256]; unsigned o = 0, n = 0, gave = 0;
    if (!k.held) return 0;
    for (unsigned i = 0; i < XIFB_KEPT_N; i++) {
        uint8_t now[16];
        if (!(k.heard >> i & 1) || !h.dpcdGet(kXifbSinkKept[i].at, now, 16)) continue;
        for (unsigned j = 0; j < 16; j++) {
            const uint32_t a = kXifbSinkKept[i].at + j;
            if (now[j] == k.v[i][j] || xifbSinkOurs(a)) continue;
            if (n < 48) {
                if (!(n % 12)) { if (n) h.line(b); o = (unsigned)h.put(b, sizeof b, "why: panel's own, now (with the picture)"); }
                o += (unsigned)h.put(b + o, sizeof b - o, " %03x=%02x(%02x)", a, now[j], k.v[i][j]);
            }
            n++;
            if (back && kXifbSinkKept[i].back && h.dpcdPut(a, &k.v[i][j], 1)) gave++;
        }
    }
    if (n) h.line(b); else h.line("why: panel's own registers are as with the picture");
    return gave;
}
