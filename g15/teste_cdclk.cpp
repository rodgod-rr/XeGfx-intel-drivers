// c++ -o /tmp/t g15/teste_cdclk.cpp && /tmp/t   (clock da tela e marcas d'agua dos modos HiDPI)
#include <assert.h>
#include <stdio.h>
#include "../kexts/XeGfxIntelFB/xifb_cdclk.h"
#include "../kexts/XeGfxIntelFB/xifb_wm.h"
int main() {
    assert(xifbCdclkRef(0x40000100) == 38400 && xifbCdclkRef(0) == 24000 && xifbCdclkRef(0x20000000) == 19200 && !xifbCdclkRef(0xe0000000));
    assert(xifbCdclkDecimal(172800) == 0x158);            // o que o firmware deixou no G15
    const uint32_t refs[] = { 19200, 24000, 38400 };
    for (uint32_t r : refs) {
        const XifbCdclk a = xifbCdclkFor(r, 200000), b = xifbCdclkFor(r, 400000), c = xifbCdclkFor(r, 600000);
        assert(a.khz == (r == 24000 ? 312000 : 307200) && a.level == 0);
        assert(b.khz == (r == 24000 ? 552000 : 556800) && b.level == 2);
        assert(c.khz == (r == 24000 ? 648000 : 652800) && c.level == 3);
        assert(!xifbCdclkFor(r, 700000).ratio);
    }
    const uint32_t lat[] = { 3, 22, 33, 33, 33, 48, 101, 147 }, sagv = 20, khz = 285550, ht = 2000, room = 951 - 72;
    const uint32_t m[][2] = { { 1920, 1080 }, { 2560, 1440 }, { 2880, 1620 }, { 3200, 1800 }, { 3360, 1890 }, { 3840, 2160 } };
    for (auto &s : m) {
        const uint32_t rate = xifbPixelRate(khz, s[0], s[1], 1920, 1080); const XifbCdclk c = xifbCdclkFor(38400, (rate + 1) / 2);
        printf("%ux%u: %u kHz, cdclk %u;", s[0], s[1], rate, c.khz);
        for (int i = 0; i < 8; i++) { const XifbWm w = xifbWmLevel(s[0], ht, rate, i ? lat[i] : lat[0] + sagv, 31); printf(" %u%s", w.need, w.need && w.need <= room ? "" : "x"); }
        puts("");
    }
    return 0;
}
