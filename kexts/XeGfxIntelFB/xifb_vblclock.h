// The pixel clock the panel really runs at, for the length of a frame that IOGraphics gives everybody.
// The panel's EDID says what clock it wants, not what it gets. The link to a panel is usually spread (its clock swings below the
// nominal one, against radio noise), the firmware raises the pixel clock by the average it expects, and what is left is an error:
// on a Raptor Lake laptop 285.55 MHz in the EDID, M/N for 0.25 % more, 285.585 MHz in fact, 123 ppm. IOGraphics takes the time of a
// vblank every 5 s and works out all the others from the length of a frame, so there its time was up to 0.6 ms late before the next.
// No register says how much the spread is. The pipe does say when each frame began: PIPE_FRMTMSTMP, in microseconds of the display's
// clock (i915, intel_vblank.c). Over the half second in which the start measures the refresh rate anyway that is good to 2 ppm. The
// display's clock is held against macOS's meanwhile, in case the firmware left its divider wrong.
#ifndef XIFB_VBLCLOCK_H
#define XIFB_VBLCLOCK_H
#include <stdint.h>

struct XifbStamp {
    uint32_t frame = 0, at = 0;                                       // PIPE_FRMCNT, and when that frame began, us of the display's clock
    uint32_t clock = 0; uint64_t ns = 0;                              // the display's clock and macOS's, at the same moment
};

// Hz, or nominal when the two stamps do not tell: too few frames, a clock that stands still, or further from the panel's own word
// than spreading and rounding go (0.5 %: the panel rested meanwhile, or the frames are not `pixels` long)
static inline uint32_t xifbRealClock(uint32_t nominal, uint64_t pixels, const XifbStamp &a, const XifbStamp &b)
{
    const uint32_t frames = b.frame - a.frame, us = b.at - a.at, disp = b.clock - a.clock; const uint64_t mac = (b.ns - a.ns + 500) / 1000;
    if (!nominal || !pixels || b.ns <= a.ns || frames < 10 || frames > 1000 || mac < 100000 || mac > 4000000 ||
        us < 50000 || us > 8000000 || disp < 50000 || disp > 8000000 || pixels > 1ull << 26) return nominal;
    const uint64_t hz = pixels * frames * 1000000 / us * disp / mac;
    const uint64_t off = hz > nominal ? hz - nominal : nominal - hz;
    return off > nominal / 200 ? nominal : (uint32_t)hz;
}
#endif
