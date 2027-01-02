// The panel's queue that stays full (xe_drain.h), in simulated time: a panel that latches at the vblank, the family's queue (one swap at a
// time, the next one performed when it is over), a window server with three surfaces that makes one picture per refresh, and the swap worker.
#include "xe_drain.h"
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <vector>
typedef uint64_t U;                                     // us
static int bad; static bool quiet;
static void check(bool c, const char *w, const char *n) { if (!c) { bad++; if (!quiet) printf("BAD %s: %s\n", n, w); } }
struct World {
    // the machine
    unsigned active = 1080, total, lineNs; U T;
    U drawUs = 3000, gpuUs = 3000; std::map<int, U> slowDraw, slowGpu; U lateSleep = 0; bool lateOnce = false;
    // moves / rests: drags with a pause between; firstUs: the first picture of each
    std::function<bool(World &)> hold; bool on = true; U endAt = 0, moves = 0, rests = 0, firstUs = 0, drew = 0; U holdFrom = 0, holdTo = 0; int dropPic = -1;
    U now = 0; std::multimap<U, std::function<void()>> ev;
    // the plane: surface armed and surface read
    int armed = -1, live = -1, armedPic = -1, livePic = -1; std::vector<std::pair<U, int>> shown; int home = 0;
    // the family
    struct Pic { int id, surf; U input, queued; }; std::deque<Pic> q; int done = -1; Pic cur{}; bool busy = false; int front = -1;
    std::vector<int> over; std::map<int, U> gpuEnd; std::map<int, U> latency; std::vector<int> freeS{0, 1, 2}; int onPanel = -1;
    // the driver
    XeDrain d{0, 0, 0, 0}; int ahead = -1; unsigned drains = 0, tries = 0, redo = 0; std::vector<U> when;
    int nextPic = 0; bool drawing = false, tick = false; const char *name = "";
    int tornWrites = 0, unfinished = 0, crossed = 0;
    World(double hz, const char *n) : name(n) { T = (U)(1e6 / hz + .5); total = hz < 100 ? 2266 : 1133; lineNs = (unsigned)(T * 1000 / total); T = (U)total * lineNs / 1000; }
    void at(U t, std::function<void()> f) { ev.emplace(t < now ? now : t, f); }
    void run(U to) { while (!ev.empty() && ev.begin()->first <= to) { auto f = ev.begin()->second; now = ev.begin()->first; ev.erase(ev.begin()); f(); } if (to > now) now = to; }
    unsigned line() const { return (unsigned)(((now + (U)active * lineNs / 1000) % T) * 1000 / lineNs) % total; }   // vblanks start at multiples of T
    U vbl() const { return (now / T + 1) * T; }
    bool held() const { return now >= holdFrom && now < holdTo; }
    void vblank() { if (armed >= 0 && live != armed) { live = armed; livePic = armedPic; } if (livePic >= 0 && !held() && (shown.empty() || shown.back().second != livePic)) shown.push_back({now, livePic}); 
        if ((!endAt || now < endAt) && (!moves || now % (moves + rests) < moves)) { tick = true; at(now + 100, [this] { draw(); }); } at(now + T, [this] { vblank(); }); }
    void draw() {                                        // the window server
        if (!tick || drawing || freeS.empty()) return;
        tick = false; drawing = true; const int s = freeS.front(); freeS.erase(freeS.begin()); const int id = nextPic++; const U in = now;
        if (live == s || (armed == s && live != s)) tornWrites++;        // drawing over what the panel reads, or is about to
        const bool first = firstUs && now - drew > 100000; drew = now;
        const U c = first ? firstUs : slowDraw.count(id) ? slowDraw[id] : drawUs, g = slowGpu.count(id) ? slowGpu[id] : gpuUs;
        at(now + c, [=, this] { drawing = false; gpuEnd[id] = now + g; q.push_back({id, s, in, now}); latency[id] = in; perform(); draw(); });
    }
    void finish(int id, int surf) { over.push_back(id); if (onPanel >= 0 && onPanel != surf) freeS.push_back(onPanel); onPanel = surf; at(now, [this] { draw(); }); }
    void perform() {                                     // the family: the next one when the last is over
        while (!busy && !q.empty()) {
            const Pic p = q.front(); q.pop_front();
            if (p.id == dropPic) { freeS.push_back(p.surf); continue; }
            if (ahead == p.id) { ahead = -1; if (armed == p.surf && !held()) { finish(p.id, p.surf); continue; } redo++; }
            ahead = -1; busy = true; cur = p; at(now + 60, [this] { worker(); }); return;
        }
    }
    // the swap worker, in steps because the world goes on while it sleeps
    void sleepTo(U t) { U late = lateSleep; if (lateOnce) lateSleep = 0; run(t + late); }
    uint64_t ns() const { return now * 1000; }
    bool next(uint32_t us) { const U end = now + us; while (now < end && !cand()) { U t = ev.empty() ? end : ev.begin()->first; if (t >= end) { sleepTo(end); break; } run(t); if (cand()) sleepTo(now); } return cand(); }
    bool cand() const { return q.size() == 1; }
    bool ready(uint32_t us) { const U e = gpuEnd[q.front().id]; if (e > now + us) { sleepTo(now + us); return false; } if (e > now) sleepTo(e); return true; }
    void worker() {
        const Pic me = cur; if (gpuEnd[me.id] > now) { at(gpuEnd[me.id], [this] { worker(); }); return; }
        if (held()) { home++; armed = live = 100; armedPic = livePic = me.id; at(vbl() + 50, [=, this] { if (shown.empty() || shown.back().second != me.id) shown.push_back({now, me.id}); over_(me); }); return; }
        Pic p = me; const uint64_t ns = now * 1000 + 1; bool took = false;
        if (on && xe_drain_due(d, ns)) {
            tries++; const U from = now / T;
            if (xe_drain_pick(*this, active, total, lineNs)) { if (gpuEnd[q.front().id] > now) unfinished++; if (now / T != from) crossed++; p = q.front(); took = true; ahead = p.id; drains++; when.push_back(now); }
            xe_drain_tried(d, now * 1000 + 1, took);
        }
        armed = p.surf; armedPic = p.id;
        const U v = vbl();
        at(v + 60, [=, this] { if (!took) xe_drain_shown(d, now * 1000 + 1, (uint32_t)T, on && cand() ? (now - q.front().queued) * 1000 : 0); over_(me); });
    }
    void over_(const Pic &me) { busy = false; if (ahead >= 0) { over.push_back(me.id); freeS.push_back(me.surf); at(now, [this] { draw(); }); } else finish(me.id, me.surf); perform(); }
    void go(U us) { at(T, [this] { vblank(); }); run(us); }
};
struct R { double full, lat; unsigned hitch, skip, drains; };
static R look(World &w, U from) {
    R r{0, 0, 0, 0, w.drains}; double n = 0, f = 0, l = 0;
    for (size_t i = 1; i < w.shown.size(); i++) { if (w.shown[i].first < from) continue; const U in = w.latency[w.shown[i].second], t = w.shown[i].first - in; n++; l += t; f += t > w.T * 3 / 2;
        const U gap = w.shown[i].first - w.shown[i - 1].first; if (gap > w.T * 3 / 2) r.hitch++; const int s = w.shown[i].second - w.shown[i - 1].second; if (s > 1) r.skip += s - 1; }
    r.full = f / n; r.lat = l / n / 1000; return r;
}
static void sane(World &w, bool skipsOnly = true) {
    for (size_t i = 1; i < w.shown.size(); i++) check(w.shown[i].second > w.shown[i - 1].second, "an older picture came after a newer one", w.name);
    for (size_t i = 1; i < w.over.size(); i++) check(w.over[i] > w.over[i - 1], "the family's swaps ended out of order", w.name);
    check(!w.tornWrites, "a surface the panel reads was drawn over", w.name);
    check(!w.unfinished, "a picture the GPU had not finished went to the panel", w.name);
    check(!w.crossed, "chose a picture after sleeping through the vblank", w.name);
    if (skipsOnly) { R r = look(w, 0); check(r.skip == w.drains, "a picture was lost without being skipped on purpose", w.name); }
    for (size_t i = 1; i < w.when.size(); i++) check(w.when[i] - w.when[i - 1] >= 240000, "two skips within a quarter of a second", w.name);
}
static void say(World &w, const R &r) { if (!quiet) printf("ok  %-46s full %3.0f %%  input to panel %4.1f ms  late %u  skipped %u\n", w.name, r.full * 100, r.lat, r.hitch, r.skip); }
int main(int c, char **v) {
    const bool old = c > 1 && !strcmp(v[1], "old"), q = c > 1 && !strcmp(v[1], "quiet"); quiet = old || q;
    for (double hz : {48., 60., 75., 90., 120.}) for (int late = 0; late < 3; late++) {
        char n[99]; snprintf(n, sizeof n, "%.0f Hz, %s", hz, late == 0 ? "nothing late" : late == 1 ? "one late picture" : "a late picture every 3 s");
        World w(hz, n); w.on = !old; if (hz > 100) w.drawUs = w.gpuUs = 1500; if (hz == 90) w.drawUs = w.gpuUs = 2000;
        if (late == 1) w.slowDraw[60] = (U)(w.T * 1.3); if (late == 2) for (int i = 60; i < 5000; i += (int)(3 * hz)) w.slowDraw[i] = (U)(w.T * 1.3);
        w.go(20000000); sane(w); const R r = look(w, 4000000); say(w, r);
        if (!late) check(!w.tries, "tried with the queue never full", n);
        if (hz > 80) { check(!w.tries, "tried at a rate where the full queue is what keeps it smooth", n); continue; }
        if (late == 1) check(r.full == 0 && w.drains == 1, "the queue did not empty, or more than one picture went", n);
        if (late == 2) check(r.full < .5 && w.drains >= 4, "the queue stayed full", n);
    }
    if (!old) {
        { World w(60, "GPU slow for every picture"); w.gpuUs = 14500; w.slowDraw[60] = 22000; w.go(20000000); sane(w); R r = look(w, 4000000); say(w, r); check(w.tries <= 10, "kept trying where it cannot work", w.name); check(!w.drains, "skipped a picture the GPU could not have ready", w.name); }
        { World w(60, "the machine needs the full queue"); w.drawUs = 9000; w.gpuUs = 9000; w.slowDraw[60] = 26000; w.go(30000000); sane(w); R r = look(w, 4000000); say(w, r); check(w.drains <= 11, "skips too often", w.name); check(r.hitch <= w.drains + 1, "more late pictures than tries", w.name); }
        { World w(60, "filled again right after every skip"); w.slowDraw[60] = 22000; w.at(1000000, [&w] { static unsigned n; n = 0; std::function<void()> f; f = [&w] { if (w.drains != n && w.drains < 5) { n = w.drains; w.slowDraw[w.nextPic + 2] = 22000; } }; for (U t = 0; t < 15000000; t += 5000) w.at(1000000 + t, f); });
          w.go(26000000); sane(w); R r = look(w, 20000000); say(w, r); check(w.drains == 5 && r.full == 0, "did not get over a queue filled five times", w.name); for (size_t i = 1; i < w.when.size(); i++) check(w.when[i] - w.when[i - 1] < 5000000, "left the queue full for more than 5 s", w.name); }
        for (U pause : {300000, 700000}) for (U gpu : {3000, 9000}) {                 // a window dragged again and again, the queue filled at the start of each drag
            char n[80]; snprintf(n, sizeof n, "drags of 1.2 s, %llu ms apart, GPU %llu us", (unsigned long long)pause / 1000, (unsigned long long)gpu); World w(60, n); w.gpuUs = gpu; w.moves = 1200000; w.rests = pause; w.firstUs = 22000; w.go(20000000);
            for (size_t i = 1; i < w.shown.size(); i++) check(w.shown[i].second > w.shown[i - 1].second, "an older picture came after a newer one", n);
            check(!w.tornWrites && !w.unfinished && !w.crossed, "an unsafe skip", n); R r = look(w, 2000000); say(w, r);
            check(r.full < .35, "most of each drag ran behind a full queue", n); check(w.drains <= 20000000 / (w.moves + w.rests) + 2, "more than one skip a drag", n); }
        { World w(60, "light drags after heavy ones"); w.gpuUs = 14500; w.moves = 1200000; w.rests = 300000; w.firstUs = 22000; w.at(9000000, [&w] { w.gpuUs = 3000; }); w.go(21000000);
          R r = look(w, 10500000); say(w, r); check(r.full < .35, "the heavy drags left the light ones behind a full queue", w.name); check(!w.tornWrites && !w.unfinished && !w.crossed, "an unsafe skip", w.name); }
        unsigned lates = 0;
        for (U l : {500, 1500, 2900, 4000, 9000, 14000, 16000, 20000}) for (U g : {3000, 8000, 10000}) for (int k = 0; k < 8; k++) {   // the thread wakes late, at each wait of the try
            char n[60]; snprintf(n, sizeof n, "wakes %llu us late, GPU %llu us", (unsigned long long)l, (unsigned long long)g); World w(60, n); w.gpuUs = g; w.slowDraw[60] = 22000;
            w.slowDraw[72 + k] = 9000; w.at(1150000, [&w, l] { w.lateSleep = l; }); w.go(5000000); sane(w); lates += w.tries; }
        check(lates > 190, "the late wakes met no try", "late wakes");
        { World w(60, "full for a moment only"); w.slowDraw[60] = 22000; w.endAt = 1150000; w.go(3000000); sane(w); check(!w.tries, "tried for a queue full for a moment", w.name); }
        unsigned redos = 0, drops = 0, ends = 0;
        for (int k = 0; k < 400; k += 3) { World w(60, "display held at any moment around the try"); w.slowDraw[60] = 22000; const U b = 1050000 + (U)k * 2000; w.holdFrom = b; w.holdTo = b + 300000; w.go(6000000);
            for (size_t i = 1; i < w.shown.size(); i++) check(w.shown[i].second > w.shown[i - 1].second, "an older picture came after a newer one", w.name);
            redos += w.redo; check(!w.busy || w.q.size() < 3, "the queue stopped", w.name); check(w.shown.back().first > 5900000, "the panel stopped", w.name); check(!w.tornWrites, "a surface the panel reads was drawn over", w.name); }
        for (int k = 60; k < 140; k++) { World w(60, "a picture the family drops"); w.slowDraw[60] = 22000; w.dropPic = k; w.go(6000000); drops += w.drains > 0; check(w.shown.back().first > 5900000, "the panel stopped", w.name); check(!w.tornWrites, "a surface the panel reads was drawn over", w.name); }
        for (int k = 0; k < 90; k++) { World w(60, "movement ends around the try"); w.slowDraw[60] = 22000; w.endAt = 1050000 + (U)k * 7000; w.go(4000000); ends += w.drains > 0; check(w.shown.back().second == w.nextPic - 1, "the last picture is not on the panel", w.name); check(w.over.back() == w.nextPic - 1 && w.q.empty() && !w.busy, "a swap never ended", w.name); sane(w); }
        // the arithmetic alone
        for (unsigned l = 0; l < 1200; l++) { const uint32_t x = xe_drain_left(l, 1080, 1125, 14814); check(l < 1125 ? x && x <= 16667 : !x, "time to the vblank out of the frame", "lines"); check(xe_drain_wait(x) + 3000 <= x || !xe_drain_wait(x), "waits into the 3 ms", "lines"); check(!x || (uint64_t)xe_drain_wait(x) * 9 / 8 < x, "a late timer runs past the vblank", "lines"); }
        check(!xe_drain_left(5, 0, 1125, 14814) && !xe_drain_left(5, 1080, 1080, 14814) && !xe_drain_left(5, 1080, 1125, 0) && !xe_drain_left(5, 1080, 1125, 999999), "nonsense counters accepted", "lines");
        if (!quiet && !bad) printf("ok  late wakes (192 cases, %u tries)\nok  held display (134 moments, %u in the middle of a skip), dropped picture (80, %u with a skip), end of the movement (90, %u), arithmetic\n", lates, redos, drops, ends);
    }
    if (quiet) printf("%d\n", bad);
    return bad ? 1 : 0;
}
