// c++ -std=c++17 g15/teste_dc13.cpp -o /tmp/dc13 && /tmp/dc13     (xifb_dc13.h against a model of display 13's wells)
#include <cstdio>
#include <map>
#include <vector>
#include "../kexts/XeGfxIntelFB/xifb_dc13.h"
struct Gpu {
    std::map<uint32_t, uint32_t> r; int bad = 0; uint32_t stuck = 0, forced = 0; bool phyLoss = false; uint32_t dc9Max = 0;
    std::vector<uint32_t> wells;                                    // order in which wells changed: index, +100 when off
    static constexpr int idx[6] = { 0, 1, 5, 6, 7, 8 };
    bool on(int i) { return r[0x45404] & (1u << 2 * i); }
    // the well a register lives in; -1: always on
    static int home(uint32_t a) {
        for (uint32_t x : kXifbDc13Pipe) if (x == a) return 5;
        if (a == 0x44404 || a == 0x44408 || a == 0x4440c) return 5;
        if (a == 0x71008) return 6; if (a == 0x72008) return 7; if (a == 0x73008) return 8;
        if (a == 0x4438c || a == 0x45008 || a == 0x44fe8 || a == 0x44300 || a == 0x44304 || a == 0x4421c || a == 0x46000 || a == 0x45130 || a == 0x45134) return 0;
        return -1;
    }
    uint32_t rd(uint32_t a) { const int h = home(a); if (h >= 0 && !on(h)) { bad++; printf("   read of %x with its well off\n", a); return 0; } return r[a]; }
    void settle() {
        const uint32_t req = (r[0x45404] | r[0x45400] | forced);
        for (int k = 0; k < 6; k++) { const int i = idx[k]; const bool want = (req & (2u << 2 * i)) && !(stuck & (1u << i));
            if (want == on(i)) continue;
            if (want && k && !on(idx[0])) { bad++; printf("   well %d on before PW_1\n", i); }
            if (want && k > 1 && !on(1)) { bad++; printf("   well %d on before PW_2\n", i); }
            if (!want && !k) for (int j = 1; j < 6; j++) if (on(idx[j])) { bad++; printf("   PW_1 off under well %d\n", idx[j]); }
            if (!want && !k && ((r[0x46070] >> 30) & 1)) { bad++; printf("   PW_1 off with CDCLK running\n"); }
            wells.push_back(want ? i : 100 + i);
            for (int j : { 0x45400, 0x45404 }) { if (want) r[j] |= 1u << 2 * i; else r[j] &= ~(1u << 2 * i); }
            if (want) r[0x42000] |= 1u << (26 - i); else { r[0x42000] &= ~(1u << (26 - i)); for (auto &e : r) if (home(e.first) == i) e.second = 0; }
        }
    }
    void wr(uint32_t a, uint32_t v) {
        const int h = home(a); if (h >= 0 && !on(h)) { bad++; printf("   write of %x with its well off\n", a); return; }
        if ((r[0x45504] & 8) && a != 0x45504) { bad++; printf("   write of %x in DC9\n", a); }
        if (a == 0x44408) { r[a] &= ~v; return; }
        for (uint32_t d : kXifbDc13Dbuf) if (a == d) {
            if ((v >> 31) && !((r[0x46070] >> 30) & 1)) { bad++; printf("   DBUF on without CDCLK\n"); }
            v = (v & ~(1u << 30)) | ((v >> 31) << 30); }
        if (a == 0x46070) v = (v & ~(1u << 30)) | ((v >> 31) << 30);
        if (a == 0x45404 || a == 0x45400) v = (v & kXifbReq) | (r[a] & ~kXifbReq);
        r[a] = v;
        if (a == 0x45504 && (v & 8)) { for (int i : idx) if (on(i) && !(forced & (2u << 2 * i))) { bad++; printf("   DC9 with well %d on\n", i); } if (phyLoss) r[0x162100] = 0; }
        settle();
    }
    void us(uint32_t) {}
};
constexpr int Gpu::idx[6];
static Gpu latitude() {                                             // what issue 9's report shows: wells fc0f, S0 and S1 on
    Gpu g; g.r[0x42000] = 1u << 27; g.r[0x45404] = 0xa80a; g.settle(); g.wells.clear();
    g.r[0x46070] = 0xc0000022; g.r[0x46000] = 0x00780164; g.r[0x45008] = g.r[0x44fe8] = 0xc040c000; g.r[0x44300] = g.r[0x44304] = 0x0040c000;
    g.r[0x162100] = 0x80000000; g.r[0x44404] = 0xfffffffe; g.r[0x4440c] = 1; g.r[0x4438c] = 0x12345; g.r[0x45444] = 3; g.r[0x45454] = 3;
    uint32_t n = 0x1000; for (uint32_t a : kXifbDc13Pipe) g.r[a] = a == 0x4a480 ? 1 : n++;
    for (uint32_t a : kXifbDc13Core) if (a != 0x4438c) g.r[a] = n++;
    return g;
}
static bool ok(const char *what, bool c) { printf("%s %s\n", c ? "ok  " : "ERRO", what); return c; }
// everything the machine had is there again; 0x46430 keeps bit 15 and 0x4421c is all ones, on purpose
static bool same(Gpu &a, Gpu &b) {
    bool s = true;
    for (auto &e : a.r) { uint32_t w = e.second, h = b.r[e.first]; if (e.first == 0x46430) w |= 1u << 15; if (e.first == 0x4421c) w = ~0u;
        if (e.first == 0x45400) { w &= kXifbReq; h &= kXifbReq; }   // the model writes the state bits when a well changes
        if (e.first == 0x44408 || w == h) continue; printf("   %x: %08x, was %08x\n", e.first, h, w); s = false; }
    return s;
}
static bool raw(Gpu &a, Gpu &b) { for (auto &e : b.r) if (e.second != (a.r.count(e.first) ? a.r[e.first] : 0)) return false; return true; }
int main() {
    bool all = true;
    { Gpu g = latitude(), was = g; XifbDc13 d = {};
      bool r = xifbDc13Down(g, d, true);
      all &= ok("down: every well off, DC9 set, no error", r && !d.err && !(g.r[0x45404] & 0x3ffff) && (g.r[0x45504] & 8) && !g.bad);
      all &= ok("wells off last first: C B A 2 1", g.wells == std::vector<uint32_t>({ 107, 106, 105, 101, 100 })); g.wells.clear();
      xifbDc13Up(g, d); xifbDc13Pipe(g, d);
      all &= ok("wells on first to last: 1 2 A B C", g.wells == std::vector<uint32_t>({ 0, 1, 5, 6, 7 }));
      all &= ok("up: all settings as before", !d.err && !d.on && !g.bad && same(was, g));
      xifbDc13Down(g, d, true); xifbDc13Up(g, d); xifbDc13Pipe(g, d);
      all &= ok("a second sleep", !d.err && !g.bad && same(was, g)); }
    { Gpu g = latitude(); g.r[0x45400] = 0xa80a; g.r[0x45404] = 0x5405; g.settle(); Gpu was = g; XifbDc13 d = {};   // the firmware's requests only
      xifbDc13Down(g, d, true); const bool off = !(g.r[0x45404] & 0x3ffff); xifbDc13Up(g, d); xifbDc13Pipe(g, d);
      all &= ok("wells asked for by the firmware only", off && !d.err && !g.bad && same(was, g)); }
    { Gpu g = latitude(); g.r[0x71008] = 3u << 30; Gpu was = g; XifbDc13 d = {};
      all &= ok("a second screen on pipe B: refused, untouched", !xifbDc13Down(g, d, true) && d.err == 0x1000 && raw(was, g)); xifbDc13Up(g, d); all &= ok("  and the way up does nothing", raw(was, g)); }
    { Gpu g = latitude(); g.r[0x4a480] = 1u << 30; Gpu was = g; XifbDc13 d = {};
      all &= ok("the firmware's colour tables: refused, untouched", !xifbDc13Down(g, d, false) && d.err == 0x2000 && raw(was, g)); }
    { Gpu g = latitude(); g.forced = 2; Gpu was = g; XifbDc13 d = {};
      xifbDc13Down(g, d, true); const uint32_t e = d.err; xifbDc13Up(g, d); xifbDc13Pipe(g, d);
      all &= ok("PW_1 held on by someone else: reported, still comes back", e == 8 && !g.bad && same(was, g)); }
    { Gpu g = latitude(); g.phyLoss = true; XifbDc13 d = {}; xifbDc13Down(g, d, true); xifbDc13Up(g, d); all &= ok("port A's PHY lost its setup: reported", d.err == 0x200); }
    puts(all ? "all ok" : "FAILED"); return !all;
}
