// SPDX-License-Identifier: MIT
// Watermarks for one linear 32 bit plane and the 256 pixel cursor, as i915 computes them (display/skl_watermark.c:
// skl_compute_wm_params, skl_compute_plane_wm, adjust_wm_latency; display 11 to 20). A level says how much of the
// display buffer must be full for the memory to sleep that deeply: the firmware leaves only level 0 on, so the
// package cannot go below PC2 with the screen lit. Plain arithmetic, no registers: g15/teste_wm.cpp checks it outside the
// kernel against i915's own fixed point functions.
#ifndef XIFB_WM_H
#define XIFB_WM_H
#include <stdint.h>
#define XIFB_WM_LEVELS 8
struct XifbWm { uint32_t lines, blocks, need; };                 // need: smallest allocation the level works with, 0 = unusable

// the latencies the power controller gives, made usable: nothing above the first 0, and the read latency where it left it out
static inline void xifbWmLatency(uint32_t *lat, unsigned levels, uint32_t readLatency)
{
    for (unsigned i = 1; i < levels; i++)
        if (!lat[i]) { for (unsigned j = i; j < levels; j++) lat[j] = 0; levels = i; break; }
    if (!lat[0]) for (unsigned i = 0; i < levels; i++) lat[i] += readLatency;
}
// width in pixels, pixel clock in kHz, latency in us. 16.16 fixed point, rounded up like i915's
static inline XifbWm xifbWmLevel(uint32_t width, uint32_t htotal, uint32_t khz, uint32_t lat, uint32_t maxLines)
{
    XifbWm r = { 0, 0, 0 };
    if (!lat || !width || !htotal || !khz) return r;
    const uint32_t perLine = (width * 4 + 511) / 512 + 1;        // blocks of 512 bytes
    const uint32_t lineUs = (uint32_t)(((uint64_t)htotal * 1000 + khz - 1) / khz);
    const uint64_t full = ((uint64_t)lat * khz + (uint64_t)htotal * 1000 - 1) / ((uint64_t)htotal * 1000);   // lines in that time
    uint64_t sel;                                                // 16.16
    const bool tiny = 4 * htotal / 512 < 1 && width * 4 / 512 < 1;
    if (tiny || lat >= lineUs) sel = (full * perLine) << 16;
    else sel = ((((uint64_t)lat * khz * 4) << 16) + 1000 * 512 - 1) / (1000 * 512) + (1u << 16);
    uint64_t blocks = ((sel + 0xffff) >> 16) + 1;
    if (blocks < perLine) blocks = perLine;
    const uint64_t lines = (sel + ((uint64_t)perLine << 16) - 1) / ((uint64_t)perLine << 16);
    if (lines > maxLines || blocks > 2047) return r;
    r.lines = (uint32_t)lines; r.blocks = (uint32_t)blocks;
    r.need = (uint32_t)(blocks + (blocks + 9) / 10) + 1;
    return r;
}
static inline uint32_t xifbWmReg(const XifbWm &w) { return (1u << 31) | (w.lines << 14) | w.blocks; }
#endif
