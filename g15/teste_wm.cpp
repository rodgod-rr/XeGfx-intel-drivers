// c++ -std=c++17 -O1 -o /tmp/teste_wm g15/teste_wm.cpp && /tmp/teste_wm
// xifb_wm.h against i915's method1/method2 written with its fixed16 helpers (i915_fixed.h), and against what the
// firmware of the G15 5530 itself computed (levels 0 and 1 of plane 1: 4 lines, 65 blocks).
#include "../kexts/XeGfxIntelFB/xifb_wm.h"
#include <cstdio>
#include <algorithm>
typedef uint32_t u32; typedef uint64_t u64; struct fx { u32 val; };
static u32 up(fx f) { return (u32)(((u64)f.val + 0xffff) >> 16); }
static fx div_fixed16(u32 v, u32 d) { return { (u32)((((u64)v << 16) + d - 1) / d) }; }
static XifbWm i915(u32 width, u32 htotal, u32 rate, u32 latency, u32 max) {
    const u32 cpp = 4, bs = 512, bpl = width * cpp; fx pbpl = { ((bpl + bs - 1) / bs + 1) << 16 };
    u32 linetime = up(div_fixed16(htotal * 1000, rate)); XifbWm r = { 0, 0, 0 }; if (!latency) return r;
    fx m1 = div_fixed16(latency * rate * cpp, 1000 * bs); m1.val += 1 << 16;
    u32 w = latency * rate; w = (w + htotal * 1000 - 1) / (htotal * 1000);
    fx m2 = { (u32)((u64)w * pbpl.val) }, s;
    if (cpp * htotal / bs < 1 && bpl / bs < 1) s = m2; else if (latency >= linetime) s = m2; else s = m1;
    u32 blocks = std::max(up(s) + 1, up(pbpl)), lines = (u32)(((u64)s.val + pbpl.val - 1) / pbpl.val);
    if (lines > max) return r;
    r.lines = lines; r.blocks = blocks; r.need = std::max(blocks + (blocks + 9) / 10, blocks) + 1; return r;
}
int main() {
    unsigned n = 0, bad = 0; const u32 W[] = { 256, 1024, 1366, 1920, 2560, 2880, 3840 };
    for (u32 w : W) for (u32 ht = std::max(w, 1366u) + 60; ht < 4400; ht += 97) for (u32 khz = 60000; khz < 1200000; khz += 7919)
        for (u32 lat = 0; lat < 260; lat += lat < 12 ? 1 : 7) for (u32 max : { 31u, 255u }) {
            XifbWm a = xifbWmLevel(w, ht, khz, lat, max), b = i915(w, ht, khz, lat, max); n++;
            if (b.blocks > 2047) b = { 0, 0, 0 };
            if (a.lines != b.lines || a.blocks != b.blocks || a.need != b.need) { if (bad++ < 5)
                printf("w %u ht %u khz %u lat %u: %u/%u/%u i915 %u/%u/%u\n", w, ht, khz, lat, a.lines, a.blocks, a.need, b.lines, b.blocks, b.need); } }
    printf("%u casos, %u diferentes\n", n, bad);
    u32 lat[8] = { 0, 19, 30, 30, 30, 45, 98, 144 }; xifbWmLatency(lat, 8, 3);
    for (unsigned i = 0; i < 8; i++) { XifbWm p = xifbWmLevel(1920, 2080, 285580, lat[i], 31), c = xifbWmLevel(256, 2080, 285580, lat[i], 31);
        printf("nivel %u %3u us: painel %2u linhas %3u blocos (precisa %3u) %08x | cursor %2u %3u (%3u)\n", i, lat[i], p.lines, p.blocks, p.need, xifbWmReg(p), c.lines, c.blocks, c.need); }
    XifbWm f = xifbWmLevel(1920, 2080, 285580, lat[1], 31), g = xifbWmLevel(1920, 2080, 285580, lat[0] + 20, 31);
    const bool fw = xifbWmReg(g) == 0x80010041u && (xifbWmReg(f) & 0x7fffffffu) == 0x00010041u;
    printf("igual ao firmware do G15: %s\n", fw ? "sim" : "NAO"); return bad || !fw;
}
