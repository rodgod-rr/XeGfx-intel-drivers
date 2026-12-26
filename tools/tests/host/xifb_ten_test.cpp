#include "../../../kexts/XeGfxIntelFB/xifb_ten.h"
#include <cassert>
#include <cstdio>
int main() {
    using namespace XifbTen;
    Plan p{};
    const uint32_t rates[] = {810000, 324000, 540000};
    assert(plan(417960000, 4, 324000, rates, 3, p));
    assert(p.retrain && p.symbolKHz == 540000 && p.linkM == 405799 &&
           p.linkN == 524288 && p.dataN == 8388608 && p.dataM == 6086984);
    assert(plan(417960000, 4, 810000, rates, 3, p) && !p.retrain && p.symbolKHz == 810000);
    assert(plan(417960000, 4, 324000, rates, 2, p) && p.symbolKHz == 810000);
    assert(!plan(417960000, 4, 324000, rates + 1, 1, p));
    assert(!p.linkM && !p.dataM && !p.symbolKHz && !p.retrain);
    assert(plan(417960000, 2, 324000, rates, 3, p) && p.symbolKHz == 810000);
    assert(!plan(417960000, 2, 324000, rates + 1, 2, p));
    assert(!plan(417960000, 3, 324000, rates, 3, p));
    assert(!plan(417960000, 4, 270000, rates, 3, p));
    assert(!plan(0, 4, 324000, rates, 3, p));
    assert(!plan(UINT32_MAX, 4, 324000, rates, 3, p));
    assert(!plan(417960000, 4, 324000, nullptr, 1, p));
    assert(!plan(417960000, 4, 324000, rates, 9, p));
    for (unsigned lanes = 1; lanes <= 4; lanes *= 2) {
        for (uint32_t rate : rates) {
            const uint32_t limit = uint64_t(rate) * lanes * 8000 * 97 / 3000;
            assert(plan(limit, lanes, rate, &rate, 1, p) && !p.retrain);
            assert(!plan(limit + 1, lanes, rate, &rate, 1, p));
        }
    }
    puts("RGB10 link planning passed");
}
