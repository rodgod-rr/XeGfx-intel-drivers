// The built-in panel on a display mux (hybrid laptops): how this driver lets the panel go to the other GPU and takes it
// back (boot-arg xegfxmux=1), and the order in which the mux moves in between (xifb_mux_acpi.h moves it). Apart from the kext so that tools/tests/test_xifb_mux.sh can run it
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
// from the panel (the mux still points to the other GPU), 4 lit, but the link training failed twice, 5 asleep: when it wakes,
// 6 no mux this driver can move, or the firmware is not set to a mode with both GPUs, 7 the mux did not move, 8 the other
// GPU's driver could not light the panel: it came straight back
enum { XIFB_MUX_OK, XIFB_MUX_ENOW, XIFB_MUX_EDOWN, XIFB_MUX_ENOPANEL, XIFB_MUX_ETRAIN, XIFB_MUX_EASLEEP, XIFB_MUX_ENOMUX, XIFB_MUX_EMOVE, XIFB_MUX_EOTHER };
enum { XIFB_MUX_IGPU = 1, XIFB_MUX_DGPU = 2 };                      // where the mux points, as MXDS(0) answers
enum { XIFB_MUX_MHYBRID = 3, XIFB_MUX_MDYNAMIC = 4 };               // MXDM(0); 1 and 2 are "one GPU only"
// an ACPI display output address (_ADR): bits 11:8 are the kind, 4 for a digital panel built in
static inline bool xifbMuxInternal(uint32_t adr) { return ((adr >> 8) & 0xf) == 4; }

struct XifbMux {
    volatile uint8_t state = XIFB_MUX_HERE; uint8_t mode = 0;
    volatile bool offline = false;                                  // what IOGraphics is told
    bool foreign = false;                                           // the other GPU may have set the panel up since
    bool moves = false, moved = false, told = false;                // away by moving the mux; it points there now; the other driver knows
    bool answers = false;                                           // and it says whether the panel is lit, or let go, when it returns
    int err = 0; uint32_t leaves = 0, backs = 0, letGoMs = 0, tries = 0;
    uint32_t dark = 0, rescued = 0;                                 // times in a row nobody showed a picture; times taken back for it
    uint32_t stuck = 0;                                             // times the panel was found stuck in self refresh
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
    m.foreign = false; m.offline = false; m.moves = false; m.state = XIFB_MUX_HERE; m.backs++;
    if (!trained) m.err = XIFB_MUX_ETRAIN;                           // shown all the same: a bad picture tells more than none
    h.hold(false);
    h.unlock(); h.tell();
    return m.err;
}

// The whole change, mux included. H also has: side(), mode(): what ACPI says, 0 for nothing usable; turn(side): moves the mux and
// waits until it reads back; prepare(): the other GPU's driver gets its GPU out of its low-power state, false if there is none
// that knows this; other(takes): tells that driver the panel is there, or about to leave; false if there is nobody to tell or,
// from a driver that did prepare, if the panel is not lit; wait(ms).
// The mux only moves with our picture stopped and macOS told, and the other driver lets go before it moves back. Waking the
// other GPU can take a second, so that comes first, with the picture still on.
template <class H> int xifbMuxGo(H &h, XifbMux &m, uint8_t mode)
{
    if (m.state != XIFB_MUX_HERE) return m.err = m.state == XIFB_MUX_AWAY ? XIFB_MUX_OK : XIFB_MUX_ENOW;
    const int fw = h.mode();
    if ((fw != XIFB_MUX_MHYBRID && fw != XIFB_MUX_MDYNAMIC) || h.side() != XIFB_MUX_IGPU) return m.err = XIFB_MUX_ENOMUX;
    h.lock(); const bool ready = h.ready(); h.unlock();
    if (!ready) return m.err = XIFB_MUX_ENOW;                       // before the other GPU is woken for nothing
    m.answers = h.prepare();
    if (xifbMuxLeave(h, m, mode)) { const int e = m.err; if (m.answers) h.other(false); return m.err = e; }
    m.moves = m.moved = true; m.told = false; m.dark = 0;                       // before it moves: a shutdown in between puts it back
    int e = XIFB_MUX_OK;
    if (!h.turn(XIFB_MUX_DGPU)) e = XIFB_MUX_EMOVE;
    else if (!(m.told = h.other(true)) && m.answers) e = XIFB_MUX_EOTHER;
    if (e) {
        if (m.answers) h.other(false);                              // not coming after all: its GPU may sleep again
        if (!h.turn(XIFB_MUX_IGPU) && e == XIFB_MUX_EOTHER) return m.err = e;   // there still: xifbMuxReturn tries again
        m.moved = false;
        xifbMuxBack(h, m);                                          // away still, if the panel does not answer: tried again later
    }
    return m.err = e;
}
template <class H> int xifbMuxReturn(H &h, XifbMux &m)
{
    if (m.state == XIFB_MUX_AWAY && m.moved) {
        if (!h.powered()) return m.err = XIFB_MUX_EASLEEP;          // nobody could light the panel now
        if (m.told) { h.other(false); if (!m.answers) h.wait(300); }
        if (h.side() != XIFB_MUX_IGPU && !h.turn(XIFB_MUX_IGPU)) {  // there already: the firmware moved it
            if (m.told) h.other(true);
            return m.err = XIFB_MUX_EMOVE;
        }
        m.moved = m.told = false;
    }
    return xifbMuxBack(h, m);
}

// While the panel is on the other GPU: looked at every WATCH_MS. Its driver may not light it again after a sleep, or lose it, and then
// nobody shows anything: true, take it back, once it was dark WATCH_DARK times in a row. A sleep of the display alone never reaches this
// framebuffer, so it cannot wait for a wake. H also has: shows(), what that driver says: 1 lit, 0 dark although macOS has the display
// on, 2 it does not have the panel, 3 dark because macOS turned the display off, below 0 it cannot tell; asked(): wanted over there.
static constexpr uint32_t XIFB_MUX_WATCH_MS = 5000, XIFB_MUX_WATCH_DARK = 4;
template <class H> bool xifbMuxWatch(H &h, XifbMux &m)
{
    const int s = m.state == XIFB_MUX_AWAY && m.moved && m.told && h.powered() && h.asked() ? h.shows() : 1;
    m.dark = s == 0 || s == 2 ? m.dark + 1 : 0;
    if (m.dark < XIFB_MUX_WATCH_DARK) return false;
    m.dark = 0; m.rescued++;
    return true;
}
// Self refresh after the way back. The panel then shows a frame it keeps itself, so it must not be allowed one before macOS has
// drawn: up() leaves it off (late()), and it is turned on here, after the first frames. For the next seconds the panel is
// asked whether it is stuck on its own frame while ours go by; once: off and on again, twice: it stays off, a picture that
// moves is worth more than the power. H also has: late(); asked(): a new request waits; frames(ms): waits for macOS's first frames,
// false if it had to stop; selfRefresh(on); selfOn(); selfStuck(); selfNever(): not again.
static constexpr uint32_t XIFB_MUX_FRAMES_MS = 3000, XIFB_MUX_LOOK_MS = 500, XIFB_MUX_LOOKS = 6;
template <class H> void xifbMuxSettle(H &h, XifbMux &m)
{
    if (m.state != XIFB_MUX_HERE || !h.late() || h.asked() || !h.frames(XIFB_MUX_FRAMES_MS)) return;
    unsigned bad = 0;
    for (unsigned i = 0; i <= XIFB_MUX_LOOKS && bad < 2; i++) {
        if (i) h.wait(XIFB_MUX_LOOK_MS);
        if (h.asked()) return;                                      // the panel is about to go: down() turns it off
        h.lock();
        const bool ours = m.state == XIFB_MUX_HERE && h.powered() && !h.panelOff();
        if (ours && !i && h.late()) h.selfRefresh(true);
        else if (ours && i && h.selfOn() && h.selfStuck()) {
            m.stuck++; h.selfRefresh(false);
            if (++bad < 2) h.selfRefresh(true); else h.selfNever();
        }
        h.unlock();
        if (!ours) return;
    }
}
// What the panel says in DPCD 0x2008 (state: 2 shows its own frame, 7 internal error) and 0x2006 (errors: link CRC, frame
// storage, SDP), against the state of our side (PSR status bits 31:29, 0: frames go out). Both change on their own, so its own
// frame counts only when it stays there with our side idle before and after, look after look.
static inline bool xifbMuxSinkError(uint8_t state, uint8_t err) { return (state & 7) == 7 || (err & 7); }
static inline bool xifbMuxSinkAlone(uint8_t state, uint32_t before, uint32_t after) { return (state & 7) == 2 && !(before >> 29) && !(after >> 29); }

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
