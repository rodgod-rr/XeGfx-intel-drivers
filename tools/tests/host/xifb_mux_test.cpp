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
        isLate = true; selfNow = false; drew = 0;
        trained = !trainFails; if (trainFails) trainFails--;
        return trained;
    }
    bool sink_() { return answered; }
    bool quiet() { if (!lockOn) no("quiet without the lock"); if (!m.foreign) read(); quieted = true; return true; }
    void hold(bool on) { held = on; if (!lockOn) no("hold without the lock"); }
    void tell() { if (lockOn) no("IOGraphics called with the lock held"); seen = !m.offline; if (!seen && !stuck) drawing = false; if (seen) drawing = true; }
    uint32_t letGo() { if (lockOn) no("waits with the lock held"); if (sleepAt) { sleep(); if (wakeInLetGo) wake(); } return stuck ? 2000 : 300; }
    // --- the mux in ACPI and the other GPU's driver ---
    int fwMode = 3, obeys = 99, turns = 0; bool hasMux = true, hasOther = true, otherShows = false;
    int side() { return !hasMux ? 0 : muxOther ? 2 : 1; }
    int mode() { return hasMux ? fwMode : 0; }
    bool turn(int to) {
        turns++;
        if (lockOn) no("the mux moves with the lock held");
        if (seen || m.state != XIFB_MUX_AWAY) no("the mux moves with the display still ours");
        if (!held || (!off && !quieted)) no("the mux moves under a running picture");
        if (to == 1 && otherShows) no("the mux moves back while the other driver shows its picture");
        if (to == 1 && asleep) no("the mux moves back while asleep");
        if (obeys <= 0) return side() == to;
        obeys--;
        if (to == 2) touched(true); else muxOther = false;
        return true;
    }
    bool answers = true, cannotLight = false, otherHeld = false; int prepares = 0;   // the other driver: one that knows "get ready"
    bool prepare() { if (lockOn) no("waits with the lock held"); if (!seen || off || held) no("the picture is gone before the other GPU is awake"); if (!hasOther || !answers) return false; otherHeld = true; prepares++; return true; }
    bool other(bool takes) {
        if (lockOn) no("waits with the lock held");
        if (takes && !muxOther) no("the other driver told before the mux moved");
        if (!hasOther) return false;
        if (takes && answers && !otherHeld && !everShown) no("the other GPU was not woken first");
        otherHeld = false;
        if (takes && cannotLight) return !answers;
        otherShows = takes; everShown |= takes; return true;
    }
    bool everShown = false;                                           // it can take the panel again by itself
    int waits = 0;
    void wait(uint32_t) { waits++; if (lockOn) no("waits with the lock held"); if (sleepsInLook) { sleepsInLook = false; sleep(); } if (askedInLook) { askedInLook = false; asks = 1; } }
    // --- self refresh after the way back: the panel keeps the frame it has when it is allowed one ---
    bool isLate = false, selfNow = false, never = false, noFrames = false, sleepsInFrames = false, wakesAtOnce = false, sleepsInLook = false, askedInLook = false; int drew = 0, sticks = 0, asks = 0, framesAsked = 0;
    bool stuckNow = false; int selfOns = 0;
    bool late() { return isLate; }
    bool asked() { return asks > 0; }
    bool frames(uint32_t most) {
        framesAsked++;
        if (lockOn) no("waits with the lock held");
        if (most < 1000 || most > 5000) no("waits too short or too long for the first frames");
        if (sleepsInFrames) { sleepsInFrames = false; sleep(); if (wakesAtOnce) wake(); return false; }
        if (!noFrames) drew = 5;
        return true;
    }
    void selfRefresh(bool on) {
        if (!lockOn) no("self refresh changed without the lock");
        if (off || asleep || m.state != XIFB_MUX_HERE) no("self refresh changed with the panel off or not ours");
        if (on && !drew && !noFrames) no("self refresh before macOS drew");
        if (on && selfNow) no("self refresh on twice");
        if (on && !selfNow) { selfOns++; stuckNow = sticks > 0; if (sticks) sticks--; }
        if (!on) stuckNow = false;
        selfNow = on; isLate = false;
    }
    bool selfOn() { return selfNow; }
    bool selfStuck() { if (!lockOn) no("the panel asked without the lock"); return stuckNow; }
    void selfNever() { if (selfNow) no("given up with self refresh on"); never = true; }
    // --- powerBody() ---
    void sleep() {
        lock(); held = true; asleep = true; unlock();
        lock(); if (panelSleep && !off) { if (!m.foreign) read(); off = true; selfNow = stuckNow = false; } unlock();
    }
    void wake() {
        lock(); const bool away = m.away();
        if (off && !away) { off = false; trained = true; isLate = false; selfNow = true; }
        asleep = false; if (!away) held = false;
        unlock();
    }
    // --- checks ---
    void here() { if (m.state != XIFB_MUX_HERE || m.offline || m.foreign || off || held || !seen || !drawing) no("not fully back"); if (bits != 0x18000) no("power saving lost"); if (lockOn) no("lock left held"); if (otherHeld || otherShows) no("the other GPU kept awake"); }
    void away() { if (m.state != XIFB_MUX_AWAY || !m.offline || !held || seen) no("not fully away"); if (lockOn) no("lock left held"); }
    void touched(bool changes) { muxOther = true; if (changes) { sink.r[0x10a] = 9; sink.r[0x170] = 1; sink.r[0x720] = 1; sink.r[0x722] = 77; } }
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
          h.touched(true); h.muxOther = false; int b = xifbMuxBack(h, h.m); h.here();
          end("goes and comes back, the panel's settings as they were", h, !e && !b && o && dp(h, 0x10a) == 1 && dp(h, 0x170) == 0 && dp(h, 0x720) == 0 && dp(h, 0x722) == 77 && h.m.tries == 1); }
        { H h = fresh(); bool c = true;
          for (int i = 0; i < 50; i++) { c &= !xifbMuxLeave(h, h.m, mode); h.away(); h.touched(i & 1); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here(); }
          end("fifty times", h, c && h.m.leaves == 50 && h.m.backs == 50); }
        for (int ps = 0; ps < 2; ps++) {
            H h = fresh(); h.panelSleep = ps; bool c = !xifbMuxLeave(h, h.m, mode); h.touched(true);
            h.sleep(); c &= xifbMuxBack(h, h.m) == XIFB_MUX_EASLEEP && h.m.state == XIFB_MUX_AWAY;
            h.wake(); h.away(); c &= ps || mode == XIFB_MUX_OFF ? h.off : !h.off;
            h.sleep(); h.wake(); h.away(); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here();
            end(ps ? "sleeps twice while away, panel off in sleep" : "sleeps twice while away, panel left on in sleep", h, c && dp(h, 0x10a) == 1);
        }
        for (int w = 0; w < 2; w++) {
            H h = fresh(); h.sleepAt = 1; h.wakeInLetGo = w; bool c = !xifbMuxLeave(h, h.m, mode); h.sleepAt = 0;
            if (!w) h.wake();
            h.away(); h.touched(true); h.muxOther = false; c &= !xifbMuxBack(h, h.m); h.here();
            end(w ? "display sleep and wake while macOS lets go" : "display sleep while macOS lets go", h, c && dp(h, 0x10a) == 1);
        }
        { H h = fresh(); bool c = !xifbMuxLeave(h, h.m, mode); h.touched(true);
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
    printf("-- with the mux in ACPI\n");
    for (uint8_t mode = XIFB_MUX_OFF; mode <= XIFB_MUX_LINK; mode++) {
        { H h = fresh(); bool c = true;
          for (int i = 0; i < 20; i++) { c &= !xifbMuxGo(h, h.m, mode); h.away(); c &= h.muxOther && h.otherShows && h.m.moved && h.m.told; c &= !xifbMuxReturn(h, h.m); h.here(); c &= !h.muxOther && !h.otherShows && !h.m.moved && !h.m.moves; }
          end("goes and comes back twenty times", h, c && dp(h, 0x10a) == 1 && dp(h, 0x170) == 0); }
        { H h = fresh(); h.answers = false; bool c = !xifbMuxGo(h, h.m, mode); h.away(); c &= h.m.told && !h.m.answers && h.otherShows; c &= !xifbMuxReturn(h, h.m) && h.waits == 1; h.here(); end("an older other driver: told, and given time to let go", h, c); }
        { H h = fresh(); bool c = !xifbMuxGo(h, h.m, mode) && h.prepares == 1 && !xifbMuxReturn(h, h.m) && !h.waits; h.here(); end("a driver that answers: no blind wait", h, c); }
        { H h = fresh(); h.cannotLight = true; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_EOTHER && !h.muxOther && h.turns == 2; h.here(); end("the other driver cannot light it: straight back", h, c && !h.m.moved && !h.m.moves); }
        { H h = fresh(); h.cannotLight = true; h.obeys = 1; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_EOTHER && h.muxOther && h.m.moved && !h.otherHeld; h.away(); h.obeys = 9; c &= !xifbMuxReturn(h, h.m); h.here(); end("cannot light it, and the mux does not come back at once", h, c); }
        { H h = fresh(); h.answers = false; h.cannotLight = true; bool c = !xifbMuxGo(h, h.m, mode) && h.m.told; h.away(); c &= !xifbMuxReturn(h, h.m); h.here(); end("an older driver that cannot say so: away until asked back", h, c); }
        if (mode == XIFB_MUX_OFF) { H h = fresh(); h.downFails = 1; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_EDOWN && !h.turns && !h.otherHeld; h.here(); end("the panel does not go off: the other GPU may sleep again", h, c); }
        { H h = fresh(); h.hasOther = false; bool c = !xifbMuxGo(h, h.m, mode); h.away(); c &= h.m.moved && !h.m.told; c &= !xifbMuxReturn(h, h.m); h.here(); end("the other driver cannot be told", h, c); }
        { H h = fresh(); h.obeys = 0; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_EMOVE && !h.muxOther; h.here(); end("the mux does not move: the panel is lit here again", h, c && !h.m.moved && !h.m.moves); }
        { H h = fresh(); h.obeys = 1; bool c = !xifbMuxGo(h, h.m, mode) && xifbMuxReturn(h, h.m) == XIFB_MUX_EMOVE; h.away(); c &= h.otherShows && h.m.moved && h.muxOther;
          h.obeys = 9; c &= !xifbMuxReturn(h, h.m); h.here(); end("the mux does not come back: the other GPU keeps the picture", h, c); }
        { H h = fresh(); bool c = !xifbMuxGo(h, h.m, mode); h.sleep(); const int n = h.turns; c &= xifbMuxReturn(h, h.m) == XIFB_MUX_EASLEEP && h.turns == n && h.muxOther; h.wake(); h.away();
          c &= !xifbMuxReturn(h, h.m); h.here(); end("asked back while asleep: nothing moves until the wake", h, c); }
        { H h = fresh(); bool c = !xifbMuxGo(h, h.m, mode); const int n = h.turns; h.sleep(); h.muxOther = false; h.wake(); h.away(); c &= !xifbMuxReturn(h, h.m) && h.turns == n && !h.otherShows; h.here();
          end("the firmware moved it back during sleep", h, c && !h.m.moved); }
        for (int fw = 0; fw <= 4; fw++) {
            H h = fresh(); h.fwMode = fw; const bool may = fw >= 3; const int e = xifbMuxGo(h, h.m, mode);
            if (may) h.away(); else h.here();
            char w[64]; snprintf(w, sizeof w, "firmware mode %d: %s", fw, may ? "moves" : "refused, nothing touched"); end(w, h, may ? !e : e == XIFB_MUX_ENOMUX && !h.downs && !h.turns);
        }
        { H h = fresh(); h.muxOther = true; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_ENOMUX && h.m.state == XIFB_MUX_HERE && !h.m.moved; end("the mux points to the other GPU already: refused, nothing touched", h, c && !h.downs && !h.turns); }
        { H h = fresh(); h.hasMux = false; bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_ENOMUX; h.here(); end("no mux in ACPI: refused, nothing touched", h, c && !h.downs && !h.turns); }
        { H h = fresh(); h.sleep(); bool c = xifbMuxGo(h, h.m, mode) == XIFB_MUX_ENOW && !h.turns && !h.prepares; h.wake(); h.here(); end("refused while asleep, the mux not touched", h, c); }
        { H h = fresh(); h.sleepAt = 1; bool c = !xifbMuxGo(h, h.m, mode) && h.muxOther; h.sleepAt = 0; h.wake(); h.away(); c &= !xifbMuxReturn(h, h.m); h.here(); end("display sleep on the way out", h, c); }
    }
    printf("-- self refresh after the way back\n");
    auto trip = [](H &h) { return !xifbMuxGo(h, h.m, XIFB_MUX_OFF) && !xifbMuxReturn(h, h.m) && h.isLate && !h.selfNow; };
    { H h = fresh(); bool c = trip(h); xifbMuxSettle(h, h.m); h.here(); c &= h.selfNow && !h.isLate && h.selfOns == 1 && !h.m.stuck && !h.never && h.waits == (int)XIFB_MUX_LOOKS;
      xifbMuxSettle(h, h.m); end("off until macOS has drawn, then on, once", h, c && h.selfOns == 1 && h.framesAsked == 1); }
    { H h = fresh(); h.noFrames = true; bool c = trip(h); xifbMuxSettle(h, h.m); end("nothing drawn in time: on all the same", h, c && h.selfNow && h.selfOns == 1); }
    { H h = fresh(); h.sticks = 1; bool c = trip(h); xifbMuxSettle(h, h.m); end("the panel is stuck once: off and on again", h, c && h.selfNow && !h.stuckNow && h.selfOns == 2 && h.m.stuck == 1 && !h.never); }
    { H h = fresh(); h.sticks = 9; bool c = trip(h); xifbMuxSettle(h, h.m); end("stuck again: it stays off", h, c && !h.selfNow && h.selfOns == 2 && h.m.stuck == 2 && h.never); }
    for (int ps = 0; ps < 2; ps++) {
        H h = fresh(); h.panelSleep = ps; h.sleepsInFrames = true; bool c = trip(h); xifbMuxSettle(h, h.m); c &= !h.selfNow && h.asleep; h.wake(); xifbMuxSettle(h, h.m); h.here();
        end(ps ? "display sleep before the first frame, panel off in sleep" : "display sleep before the first frame, panel left on", h, c && h.selfNow && !h.isLate);
    }
    { H h = fresh(); h.panelSleep = false; h.sleepsInFrames = h.wakesAtOnce = true; bool c = trip(h); xifbMuxSettle(h, h.m); c &= !h.selfNow && h.isLate; xifbMuxSettle(h, h.m); h.here();
      end("a short display sleep before the first frame: waits again", h, c && h.selfNow && h.framesAsked == 2); }
    for (int ps = 0; ps < 2; ps++) {
        H h = fresh(); h.panelSleep = ps; h.sticks = 9; h.sleepsInLook = true; bool c = trip(h); xifbMuxSettle(h, h.m);
        end(ps ? "display sleep while looking, panel off in sleep: nothing touched" : "display sleep while looking, panel left on: nothing touched", h, c && h.selfOns == 1 && !h.m.stuck);
    }
    { H h = fresh(); bool c = trip(h); h.asks = 1; xifbMuxSettle(h, h.m); c &= !h.selfOns && !h.framesAsked; h.asks = 0; c &= trip(h); xifbMuxSettle(h, h.m); h.here(); end("asked away again at once: it does not wait", h, c && h.selfNow); }
    { H h = fresh(); h.sticks = 9; h.askedInLook = true; bool c = trip(h); xifbMuxSettle(h, h.m); end("asked away while looking: it stops looking", h, c && h.waits == 1 && !h.m.stuck); }
    { H h = fresh(); bool c = !xifbMuxGo(h, h.m, XIFB_MUX_OFF); h.isLate = true; xifbMuxSettle(h, h.m); end("not while the panel is away", h, c && !h.framesAsked && !h.selfOns); }
    // the panel over there, looked at now and then
    struct W { bool want = true, on = true; int says = 1; unsigned n = 0; bool asked() { return want; } bool powered() { return on; } int shows() { n++; return says; } };
    { H h = fresh(); bool c = true; auto there = [] { XifbMux m; m.state = XIFB_MUX_AWAY; m.moved = m.told = true; return m; };
      auto looks = [](W &w, XifbMux &m, int n) { int k = 0; for (int i = 0; i < n; i++) k += xifbMuxWatch(w, m); return k; };
      const int D = XIFB_MUX_WATCH_DARK; c &= D * XIFB_MUX_WATCH_MS == 20000;
      { W w; XifbMux m = there(); c &= !looks(w, m, 100) && w.n == 100; } end("watched: lit over there, it stays", h, c); c = true;
      for (int s : { 0, 2 }) { W w; w.says = s; XifbMux m = there(); c &= !looks(w, m, D - 1) && looks(w, m, 1) == 1 && m.rescued == 1 && !m.dark; } end("watched: dark, or not over there after all: taken back", h, c); c = true;
      { W w; XifbMux m = there(); for (int i = 0; i < 20; i++) { w.says = 0; c &= !looks(w, m, D - 1); w.says = i & 1 ? 1 : 3; c &= !looks(w, m, 1); } c &= !m.rescued; } end("watched: lit again in time: counted from the start", h, c); c = true;
      { W w; w.says = 3; XifbMux m = there(); c &= !looks(w, m, 1000); } end("watched: the display is asleep: that is no fault", h, c); c = true;
      { W w; w.says = -1; XifbMux m = there(); c &= !looks(w, m, 1000); } end("watched: a driver that cannot tell is left alone", h, c); c = true;
      { W w; w.says = 0; XifbMux m = there(); c &= !looks(w, m, D - 1); w.on = false; c &= !looks(w, m, 1); w.on = true; c &= !looks(w, m, D - 1) && looks(w, m, 1) == 1; } end("watched: asleep in between: counted from the start", h, c); c = true;
      { W w; w.says = 0; w.want = false; XifbMux m = there(); c &= !looks(w, m, 100) && !w.n; } end("watched: asked back already: that decides", h, c); c = true;
      for (int k = 0; k < 4; k++) { W w; w.says = 0; XifbMux m = there(); if (k == 0) m.moved = false; else if (k == 1) m.told = false; else m.state = k == 2 ? XIFB_MUX_HERE : XIFB_MUX_BACK; c &= !looks(w, m, 100) && !w.n; }
      end("watched: here, on its way, or moved by somebody else: not asked", h, c); }
    { H h = fresh(); h.m.dark = 3; bool c = !xifbMuxGo(h, h.m, XIFB_MUX_OFF) && !h.m.dark; end("a new change starts its own count", h, c); }
    { const uint32_t idle = 0x04010001, sr = 0xc4010010; H h = fresh();
      bool c = xifbMuxSinkAlone(2, idle, idle) && !xifbMuxSinkAlone(2, sr, idle) && !xifbMuxSinkAlone(2, idle, sr) && !xifbMuxSinkAlone(0, idle, idle) && !xifbMuxSinkAlone(4, idle, idle) && xifbMuxSinkAlone(0xa, idle, idle);
      c &= xifbMuxSinkError(7, 0) && xifbMuxSinkError(0, 1) && xifbMuxSinkError(2, 2) && xifbMuxSinkError(2, 4) && !xifbMuxSinkError(2, 0) && !xifbMuxSinkError(0, 8) && !xifbMuxSinkError(3, 0);
      end("what the panel says", h, c); }
    { bool c = xifbMuxInternal(0x8000a450) && xifbMuxInternal(0x80010400) && xifbMuxInternal(0x400);
      for (uint32_t a : { 0x100u, 0x200u, 0x300u, 0x8000a330u, 0x80010100u, 0u, 0x20000u }) c &= !xifbMuxInternal(a);
      H h = fresh(); end("only an internal panel's address counts", h, c); }
    printf(total ? "FAIL: %d\n" : "all ok\n", total);
    return total != 0;
}
