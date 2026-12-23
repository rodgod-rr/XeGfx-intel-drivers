// The built-in panel on a display mux (hybrid laptops): how this driver lets the panel go to the other GPU and takes it
// back (boot-arg xegfxmux=1). It does not move the mux itself. Apart from the kext so that tools/tests/test_xifb_mux.sh can run it
// against a model of the panel, the mux and WindowServer.
//
// Letting go: macOS is told first that the display is gone, and given time to stop drawing to it; only then the picture
// stops. Taking back: the panel is lit with a new link training first, and only then macOS is told. The panel's own
// settings (DPCD) are read while it is still ours: afterwards they are the other GPU's, and must not be mistaken for
// what the firmware chose.
#ifndef XIFB_MUX_H
#define XIFB_MUX_H
#include <stdint.h>

enum : uint8_t { XIFB_MUX_HERE, XIFB_MUX_LEAVING, XIFB_MUX_AWAY, XIFB_MUX_BACK };
enum : uint8_t { XIFB_MUX_OFF = 1, XIFB_MUX_LINK = 2 };             // away with panel power, port and PLL off, or with them left on
// err: 0 fine, 1 not possible now (asleep, another test running, no panel link), 2 the panel did not go off, 3 no answer
// from the panel (the mux still points to the other GPU), 4 lit, but the link training failed twice, 5 asleep: when it wakes
enum { XIFB_MUX_OK, XIFB_MUX_ENOW, XIFB_MUX_EDOWN, XIFB_MUX_ENOPANEL, XIFB_MUX_ETRAIN, XIFB_MUX_EASLEEP };

struct XifbMux {
    volatile uint8_t state = XIFB_MUX_HERE; uint8_t mode = 0;
    volatile bool offline = false;                                  // what IOGraphics is told
    bool foreign = false;                                           // the other GPU may have set the panel up since
    int err = 0; uint32_t leaves = 0, backs = 0, letGoMs = 0, tries = 0;
    bool away() const { return state == XIFB_MUX_AWAY || state == XIFB_MUX_BACK; }
    bool reach() const { return state != XIFB_MUX_AWAY; }           // the panel's AUX channel is ours to use
};

// H: lock(), unlock(): against power and mode changes; ready(): awake, lit, nothing else going on; powered(): the display is
// not in a power state below "on"; panelOff();
// down(again), up(): panel, port and PLL, again: undoes the up() before it, up() says whether the link trained; sink():
// whether the panel answered in up();
// quiet(): self refresh and DC states off and the panel's settings read, the link left on; hold(on): no more flips, the
// plane on the firmware's surface; tell(): IOGraphics looks at the connection again; letGo(): waits for that, in ms
template <class H> int xifbMuxLeave(H &h, XifbMux &m, uint8_t mode)
{
    if (m.state == XIFB_MUX_AWAY) return m.err = XIFB_MUX_OK;
    h.lock();
    if (m.state != XIFB_MUX_HERE || !h.ready()) { h.unlock(); return m.err = XIFB_MUX_ENOW; }
    m.state = XIFB_MUX_LEAVING; m.mode = mode; m.offline = true;
    h.unlock();                                                     // a display sleep must be able to pass meanwhile
    h.tell();
    m.letGoMs = h.letGo();
    h.lock();
    h.hold(true);
    // off already: a display sleep came first, and its way down read the panel's settings as ours
    const bool ok = h.panelOff() || (mode == XIFB_MUX_LINK ? h.quiet() : h.down(false));
    if (!ok) {
        m.offline = false; m.state = XIFB_MUX_HERE;
        if (h.powered()) h.hold(false);
        h.unlock(); h.tell();
        return m.err = XIFB_MUX_EDOWN;
    }
    m.foreign = true; m.state = XIFB_MUX_AWAY; m.leaves++;
    h.unlock();
    return m.err = XIFB_MUX_OK;
}

template <class H> int xifbMuxBack(H &h, XifbMux &m)
{
    h.lock();
    if (m.state != XIFB_MUX_AWAY) { h.unlock(); return m.err = XIFB_MUX_OK; }
    if (!h.powered()) { h.unlock(); return m.err = XIFB_MUX_EASLEEP; }
    m.state = XIFB_MUX_BACK; m.err = XIFB_MUX_OK;
    bool lit = h.panelOff() || h.down(false);                             // a link left on has lost the panel: from the start
    bool trained = false;
    for (m.tries = 0; lit && m.tries < 2 && !trained;) {
        if (m.tries++) lit = h.down(true);
        if (lit) trained = h.up();
        if (lit && !h.sink()) {
            h.down(true); m.state = XIFB_MUX_AWAY;
            h.unlock();
            return m.err = XIFB_MUX_ENOPANEL;
        }
    }
    m.foreign = false; m.offline = false; m.state = XIFB_MUX_HERE; m.backs++;
    if (!trained) m.err = XIFB_MUX_ETRAIN;                           // shown all the same: a bad picture tells more than none
    h.hold(false);
    h.unlock(); h.tell();
    return m.err;
}

// Settings of the panel that another GPU may leave behind and that the way up does not write anyway: eDP configuration
// (scrambler reset, framing), FEC, stream compression, and brightness over AUX instead of the PWM signal.
static constexpr uint32_t kXifbMuxDpcd[] = { 0x10a, 0x120, 0x160, 0x721, 0x722, 0x723, 0x720 };
#define XIFB_MUX_DPCDS (sizeof kXifbMuxDpcd / sizeof kXifbMuxDpcd[0])
struct XifbMuxSink { uint8_t v[XIFB_MUX_DPCDS]; uint8_t valid; };   // valid: one bit each
template <class A> void xifbMuxSinkRead(A &a, XifbMuxSink &s)
{
    s.valid = 0;
    for (unsigned i = 0; i < XIFB_MUX_DPCDS; i++) { s.v[i] = 0; if (a.get(kXifbMuxDpcd[i], &s.v[i])) s.valid |= (uint8_t)(1u << i); }
}
// before the link training; self refresh off as well (0x170), the driver turns its own on again later. Returns how many differed
template <class A> unsigned xifbMuxSinkWrite(A &a, const XifbMuxSink &s)
{
    unsigned n = 0; uint8_t v = 0;
    if (a.get(0x170, &v) && v) { v = 0; a.put(0x170, v); n++; }
    for (unsigned i = 0; i < XIFB_MUX_DPCDS; i++) {
        if (!(s.valid & (1u << i))) continue;
        v = 0;
        if (a.get(kXifbMuxDpcd[i], &v) && v != s.v[i]) { a.put(kXifbMuxDpcd[i], s.v[i]); n++; }
    }
    return n;
}
#endif
