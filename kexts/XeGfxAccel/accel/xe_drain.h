// A frame that comes late fills the panel's queue: WindowServer makes one picture per refresh and the panel shows one per refresh, so the
// queue stays full until the movement ends and every picture reaches the panel one refresh later than it could. Measured at 60 Hz on
// the G15: 62 ms from the input to the panel with it full, 43 ms without. With the queue full for a while, one refresh shows the
// newest picture instead of the next one, and both are over at the same vblank. Outside the kernel: tools/tests/test_xe_drain.sh
#pragma once
#include <stdint.h>
#define XE_DRAIN_FULL   30u             // pictures in a row that found the next one waiting: half a second at 60 Hz
#define XE_DRAIN_WAIT   3000000ull      // ns the next one must have waited to count, and the time kept free before the vblank
#define XE_DRAIN_GAP    1000000000ull   // ns between two tries; doubles up to the next while the queue fills again soon after
#define XE_DRAIN_GAPMAX 4000000000ull   // 8 s left a queue full for 6 s on the G15: a second heavy frame had filled it 0.06 s after it was emptied
// Shortest refresh it works for, us: 75 Hz. At 120 Hz the pictures that take longer than one refresh fill the queue again every 0.3 to 2 s, each
// time with a picture shown twice, and the full queue is what hides the others: on the G15, 14.5 ms and 24 late pictures with it, 14.5 and 25 without.
#define XE_DRAIN_FRAME  13000u
struct XeDrain { unsigned streak; uint64_t last, gap; };
// a picture is on the panel; `frame`: the refresh, us, 0 = not known; `waited`: ns since the one after it was queued, 0 = none is
static inline void xe_drain_shown(XeDrain &d, uint32_t frame, uint64_t waited) { d.streak = frame >= XE_DRAIN_FRAME && waited >= XE_DRAIN_WAIT ? d.streak + 1 : 0; }
static inline bool xe_drain_due(const XeDrain &d, uint64_t now) { return d.streak >= XE_DRAIN_FULL && (!d.last || now - d.last >= d.gap); }
static inline void xe_drain_tried(XeDrain &d, uint64_t now, bool skipped)
{
    const bool soon = d.last && now - d.last < 2 * d.gap;
    d.gap = !d.gap || (skipped && !soon) ? XE_DRAIN_GAP : d.gap >= XE_DRAIN_GAPMAX / 2 ? XE_DRAIN_GAPMAX : d.gap * 2;
    d.last = now; d.streak = 0;
}
// us until a picture handed over now lands: the start of the next vblank. 0 = the counters make no sense
static inline uint32_t xe_drain_left(unsigned line, unsigned active, unsigned total, unsigned lineNs)
{
    if (!lineNs || !active || total <= active || line >= total) return 0;
    const uint64_t frame = (uint64_t)total * lineNs / 1000;
    if (frame < 3000 || frame > 50000) return 0;
    return (uint32_t)((uint64_t)(line < active ? active - line : total - line + active) * lineNs / 1000);
}
// how much of that may be waited: XE_DRAIN_WAIT stays free, and a timer may fire 1/8 of its interval late
static inline uint32_t xe_drain_wait(uint32_t left)
{
    const uint32_t keep = (uint32_t)(XE_DRAIN_WAIT / 1000);
    if (left < keep + 250) return 0;
    const uint32_t a = left - keep, b = (left - 120) / 8 * 7;
    return a < b ? a : b;
}
// D: line(); ns() a clock; next(us) waits for a newer picture to be queued; ready(us) waits for the GPU to finish it. True: show it instead.
template <class D> static inline bool xe_drain_pick(D &d, unsigned active, unsigned total, unsigned lineNs)
{
    const uint64_t t0 = d.ns();
    const uint32_t left = xe_drain_left(d.line(), active, total, lineNs), us = xe_drain_wait(left);
    if (!us || !d.next(us)) return false;
    const uint32_t now = xe_drain_left(d.line(), active, total, lineNs);
    if (!now || now > left) return false;                    // slept through the vblank
    if (!d.ready(xe_drain_wait(now))) return false;
    const uint32_t end = xe_drain_left(d.line(), active, total, lineNs);
    return end && end <= now && d.ns() - t0 < (uint64_t)left * 1000;   // the line alone does not show a whole refresh slept away
}
