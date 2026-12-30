// The time of the vblank after the panel has been in self refresh.
// IOGraphics takes the time of one vblank, turns the interrupt off and works out all the others from it for 5 s
// (IOFramebuffer::handleVBL). Self refresh with the link off stops the pipe, and it starts again in another phase, so for up to
// 5 s WindowServer woke at the wrong moment of the frame. Linux keeps the interrupt on while somebody needs the vblank, and the
// panel does not rest meanwhile. Here IOGraphics gets the next vblanks after a rest, which it takes as any other: it notes the
// time and turns the interrupt off again.
// Not at the first frame, but at the second: a frame that stands alone (a cursor that blinks, a clock) needs no right time, and the
// interrupt would keep the panel from resting for longer (two blinks a second: 0.15 W on a Raptor Lake laptop). With a second one
// the picture moves and the panel is awake anyway. By then one vblank is enough: with the DC states on, leaving self refresh makes
// an extra one right after the link training, still out of step (i915, intel_psr.c), which is where the first frame is taken, and
// the second is only accepted after that. The frames run evenly from there.
// A rest needs `idle` whole frames without a change. So a gap half a frame shorter than that between two frames handed over may
// hide one, whoever woke the panel meanwhile (the cursor does too), and a shorter gap cannot.
#ifndef XIFB_VBLREST_H
#define XIFB_VBLREST_H
#include <stdint.h>

#define XIFB_VBLREST_MAX 8u

struct XifbVblRest {
    uint64_t last = 0;                                                // when a frame was last handed over
    volatile uint32_t left = 0;                                       // vblanks still to pass on
    bool alone = false;                                               // the last frame came after a rest, and no other since

    // A frame was handed over now. frame: one frame, in the unit of now. True: the interrupt is needed, for n vblanks.
    bool flip(uint64_t now, uint64_t frame, uint32_t idle, uint32_t n) {
        const uint64_t was = last;
        last = now;
        const bool rest = frame && idle && (!was || 2 * (now - was) >= frame * (2 * idle - 1)), second = alone && !rest;
        alone = rest;
        if (!second || !n) return false;
        __atomic_store_n(&left, n > XIFB_VBLREST_MAX ? XIFB_VBLREST_MAX : n, __ATOMIC_RELEASE);
        return true;
    }
    // In the interrupt, before anybody is told: whoever turns it off in answer to the last one must find nothing left.
    bool take() {
        uint32_t v = __atomic_load_n(&left, __ATOMIC_ACQUIRE);
        while (v && !__atomic_compare_exchange_n(&left, &v, v - 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
        return v != 0;
    }
    bool wanted() const { return __atomic_load_n(&left, __ATOMIC_ACQUIRE) != 0; }
};
#endif
