// A monitor on DisplayPort instead of the laptop's own panel, also one behind the HDMI converter of a small PC (issue 42).
// Its AUX channel is that of the port the picture leaves by, not the panel's: on a NUC 11 the USB-C port is 4, the mini DisplayPort 5 and
// the HDMI port 6, and channel A is silent on all of them. And nothing told anybody that the monitor had lost its power: it comes
// back with the link down and stays dark. Linux hears of it by the hot plug interrupt and trains the link again with the pipe
// running (intel_dp_retrain_link). Here the monitor is asked every two seconds, as hot plug does not tell on every port: the NUC's HDMI
// converter keeps its line up with the monitor off, and its USB-C line stayed down after the monitor answered again.
#ifndef XIFB_EXT_H
#define XIFB_EXT_H
#include <stdint.h>

// TRANS_DDI_FUNC_CTL: the port with a DisplayPort picture (1 A, 2 B, 3 C, from 4 on the Type-C ones), or 0. Display 12 and 13
static inline unsigned xifbDpPort(uint32_t func) { const unsigned p = func >> 27 & 15; return (func >> 31) && (func >> 24 & 7) == 2 && p <= 9 ? p : 0; }
static inline uint32_t xifbDdiOf(unsigned port) { return 0x64000u + 0x100u * (port - 1); }
static inline uint32_t xifbAuxOf(unsigned port) { return 0x64010u + 0x100u * (port - 1); }
// is a monitor there, by the hot plug lines: GEN11_DE_HPD_ISR (44470h) for a USB-C cable, SDEISR (c4000h) for a socket. For the log only
static inline bool xifbHpdLive(unsigned port, uint32_t de, uint32_t sde) { return port >= 4 ? (de >> (12 + port) | sde >> (20 + port)) & 1 : sde >> (15 + port) & 1; }

struct XifbExt {
    enum Do { NOTHING, WENT, BACK, TRAIN };
    unsigned port = 0; bool branch = false;                           // branch: a converter, which has the monitor behind it
    bool away = false; unsigned tries = 0, pause = 0, good = 0; uint32_t trained = 0, last = 0;

    // Once every two seconds. answers: over AUX; sinks: monitors behind a converter; ok: all lanes trained and aligned.
    // Five tries in a row, then one every 10 s: a monitor may answer and never take the picture. If what it says (state: its lanes)
    // changes in between it is asked at once: one in standby answers too
    Do look(bool answers, unsigned sinks, bool ok, uint32_t state) {
        const bool other = state != last; last = state;
        if (!answers || (branch && !sinks)) {
            const bool first = !away; away = true; tries = pause = good = 0; return first ? WENT : NOTHING;
        }
        // a converter keeps its own side of the link up; the monitor behind it is only told of the picture when the link starts
        if (ok && !(away && branch)) {
            const bool was = away; away = false; pause = 0; if (++good >= 5) tries = 0;
            return was ? BACK : NOTHING;
        }
        good = 0;
        if (pause && !other) { pause--; return NOTHING; }
        if (++tries >= 5) pause = 4;                                  // 4 looks left out: every 10 s
        return TRAIN;
    }
    void done(bool ok, uint32_t state) { last = state; if (ok) { away = false; trained++; } }
};
#endif
