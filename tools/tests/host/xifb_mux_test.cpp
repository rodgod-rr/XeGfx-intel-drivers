// xifb_mux.h (the built-in panel going to the other GPU of a hybrid laptop and back) against a model of the panel, the
// mux, IOGraphics, WindowServer and the framebuffer's own way through display sleep. Run by ../test_xifb_mux.sh.
#include <cstdio>
#include <map>
#include "xifb_mux.h"
struct Sink { std::map<uint32_t, uint8_t> r; int writes = 0; };
struct Sim {
    XifbMux m; XifbMuxSink saved = {};
    Sink sink; bool muxOther = false, power = true, trained = true, answered = true;   // the panel, and where the mux points
    bool off = false, held = false, quieted = false, lockOn = false, asleep = false;   // our side
    bool drawing = true, seen = true;                                 // WindowServer; what IOGraphics last read
    uint32_t bits = 0x18000, pw = 0; bool panelSleep = true;          // screen power bits; panel off in display sleep
    int bad = 0, trainFails = 0, downFails = 0, sleepAt = 0, ups = 0, downs = 0; bool stuck = false, wakeInLetGo = false;
    void no(const char *w) { bad++; printf("   %s\n", w); }
    // the AUX channel only reaches the panel where the mux points; 0x722 answers only later, so it was never read as ours
    bool get(uint32_t a, uint8_t *v) { if (muxOther || off) return false; if (a == 0x722 && !m.foreign) return false; *v = sink.r[a]; return true; }
    void put(uint32_t a, uint8_t v) { if (m.state == XIFB_MUX_AWAY) no("AUX write while away"); if (muxOther) return; sink.r[a] = v; sink.writes++; }
    void read() { if (m.foreign) no("the other GPU's settings read as ours"); xifbMuxSinkRead(*this, saved); }
    // --- what the kext's side does ---
    void lock() { if (lockOn) no("lock twice"); lockOn = true; }
    void unlock() { if (!lockOn) no("unlock without lock"); lockOn = false; }
    bool powered() { return !asleep; }
    bool ready() { return !asleep && !off; }
    bool panelOff() { return off; }
    bool answersNow() { return !muxOther; }
    bool down(bool again) {
        if (!lockOn) no("down without the lock");
        if (off) return true;
        if (drawing && !stuck) no("panel off while WindowServer draws");
        if (!held) no("panel off with flips allowed");
        if (downFails) { downFails--; return false; }
        if (again) bits = pw;
        if (!m.foreign) read();
        off = true; downs++; return true;
    }
    bool up() {
        if (!lockOn) no("up without the lock");
        if (!off) no("up with the panel on");
        off = false; ups++; pw = bits; answered = answersNow();
        if (!answered) { bits &= ~0x18000u; return trained = false; }    // self refresh cannot be set up in it
        if (m.foreign) xifbMuxSinkWrite(*this, saved);
        trained = !trainFails; if (trainFails) trainFails--;
        return trained;
    }
    bool sink_() { return answered; }
    bool quiet() { if (!lockOn) no("quiet without the lock"); if (!m.foreign) read(); quieted = true; return true; }
    void hold(bool on) { held = on; if (!lockOn) no("hold without the lock"); }
    void tell() { if (lockOn) no("IOGraphics called with the lock held"); seen = !m.offline; if (!seen && !stuck) drawing = false; if (seen) drawing = true; }
    uint32_t letGo() { if (lockOn) no("waits with the lock held"); if (sleepAt) { sleep(); if (wakeInLetGo) wake(); } return stuck ? 2000 : 300; }
    // --- powerBody() ---
    void sleep() {
        lock(); held = true; asleep = true; unlock();
        lock(); if (panelSleep && !off) { if (!m.foreign) read(); off = true; } unlock();
    }
    void wake() {
        lock(); const bool away = m.away();
        if (off && !away) { off = false; trained = true; }
        asleep = false; if (!away) held = false;
        unlock();
    }
    // --- checks ---
    void here() { if (m.state != XIFB_MUX_HERE || m.offline || m.foreign || off || held || !seen || !drawing) no("not fully back"); if (bits != 0x18000) no("power saving lost"); if (lockOn) no("lock left held"); }
    void away() { if (m.state != XIFB_MUX_AWAY || !m.offline || !held || seen) no("not fully away"); if (lockOn) no("lock left held"); }
    void other(bool changes) { muxOther = true; if (changes) { sink.r[0x10a] = 9; sink.r[0x170] = 1; sink.r[0x720] = 1; sink.r[0x722] = 77; } }
};
// the header wants sink() as a function; the model's panel has that name
struct H : Sim { bool sink() { return sink_(); } };
static int total = 0;
static void end(const char *w, H &h, bool c) { const bool ok = c && !h.bad; printf("%s: %s\n", ok ? "ok" : "FAIL", w); total += !ok; }
static H fresh() { H h; h.Sim::sink.r[0x10a] = 1; h.Sim::sink.r[0x120] = 0; h.Sim::sink.r[0x721] = 2; return h; }
static uint8_t dp(H &h, uint32_t a) { return h.Sim::sink.r[a]; }
int main()
{
    for (uint8_t mode = XIFB_MUX_OFF; mode <= XIFB_MUX_LINK; mode++) {
        printf("-- %s\n", mode == XIFB_MUX_OFF ? "panel power and link off" : "link left on");
        { H h = fresh(); int e = xifbMuxLeave(h, h.m, mode); h.away(); const bool o = mode == XIFB_MUX_OFF ? h.off : h.quieted && !h.off;
          h.other(true); h.muxOther = false; int b = xifbMuxBack(h, h.m); h.here();
          end("goes and comes back, the panel's settings as they were", h, !e && !b && o && dp(h, 0x10a) == 1 && dp(h, 0x170) == 0 && dp(h, 0x720) == 0 && dp(h, 0x722) == 77 && h.m.tries == 1); }
        { H h = fresh(); bool c = true;
          for (int i = 0; i < 50; i++) { c &= !xifbMuxLeave(h, h.m, mode); h.away(); h.other(i & 1); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here(); }
          end("fifty times", h, c && h.m.leaves == 50 && h.m.backs == 50); }
        for (int ps = 0; ps < 2; ps++) {
            H h = fresh(); h.panelSleep = ps; bool c = !xifbMuxLeave(h, h.m, mode); h.other(true);
            h.sleep(); c &= xifbMuxBack(h, h.m) == XIFB_MUX_EASLEEP && h.m.state == XIFB_MUX_AWAY;
            h.wake(); h.away(); c &= ps || mode == XIFB_MUX_OFF ? h.off : !h.off;
            h.sleep(); h.wake(); h.away(); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here();
            end(ps ? "sleeps twice while away, panel off in sleep" : "sleeps twice while away, panel left on in sleep", h, c && dp(h, 0x10a) == 1);
        }
        for (int w = 0; w < 2; w++) {
            H h = fresh(); h.sleepAt = 1; h.wakeInLetGo = w; bool c = !xifbMuxLeave(h, h.m, mode); h.sleepAt = 0;
            if (!w) h.wake();
            h.away(); h.other(true); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here();
            end(w ? "display sleep and wake while macOS lets go" : "display sleep while macOS lets go", h, c && dp(h, 0x10a) == 1);
        }
        { H h = fresh(); bool c = !xifbMuxLeave(h, h.m, mode); h.other(true);
          for (int i = 0; i < 3; i++) { c &= xifbMuxBack(h, h.m) == XIFB_MUX_ENOPANEL && h.off; h.away(); }
          h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here();
          end("asked back with the mux still on the other GPU: stays away, then comes", h, c && dp(h, 0x10a) == 1); }
        { H h = fresh(); bool c = !xifbMuxLeave(h, h.m, mode); h.trainFails = 1; c &= !xifbMuxBack(h, h.m); h.here(); end("link training fails once", h, c && h.m.tries == 2); }
        { H h = fresh(); bool c = !xifbMuxLeave(h, h.m, mode); h.trainFails = 9; c &= xifbMuxBack(h, h.m) == XIFB_MUX_ETRAIN; h.here(); end("link training keeps failing: shown, and said", h, c && h.m.tries == 2); }
        { H h = fresh(); h.stuck = true; bool c = !xifbMuxLeave(h, h.m, mode); h.away(); end("WindowServer does not let go in time", h, c && h.m.letGoMs == 2000); }
        { H h = fresh(); h.sleep(); bool c = xifbMuxLeave(h, h.m, mode) == XIFB_MUX_ENOW; h.wake(); h.here(); end("refused while asleep", h, c); }
        { H h = fresh(); bool c = !xifbMuxBack(h, h.m); h.here(); c &= !h.ups && !h.m.backs && !xifbMuxLeave(h, h.m, mode) && !xifbMuxLeave(h, h.m, mode); h.away(); end("asked for what already is", h, c && h.m.leaves == 1); }
    }
    { H h = fresh(); h.downFails = 1; bool c = xifbMuxLeave(h, h.m, XIFB_MUX_OFF) == XIFB_MUX_EDOWN; h.here(); end("the panel does not go off: stays here, online", h, c); }
    printf(total ? "FAIL: %d\n" : "all ok\n", total);
    return total != 0;
}
