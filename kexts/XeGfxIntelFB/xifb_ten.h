// Uncompressed RGB10 SDR, single stream, DP 8b/10b. Pure calculation.
// The caller must check panel depth, coding and the common rate list.
// A frequency does not identify a sink's eDP rate-table index.
#pragma once
#include <stdint.h>
namespace XifbTen {
struct Plan {
    uint32_t symbolKHz, linkM, linkN, dataM, dataN;
    bool retrain;
};
inline bool plan(uint32_t pixelHz, unsigned lanes, uint32_t currentKHz,
                 const uint32_t *commonKHz, unsigned count, Plan &out) {
    out = {};
    if (!pixelHz || !commonKHz || !count || count > 8 ||
        (lanes != 1 && lanes != 2 && lanes != 4)) return false;
    const uint64_t bits = uint64_t(pixelHz) * 30;
    uint32_t best = 0;
    bool seen = false;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t rate = commonKHz[i];
        if (rate < 162000 || rate > 810000) return false;
        if (rate == currentKHz) seen = true;
        // Retain 3% headroom as a conservative policy.
        if (bits * 100 > uint64_t(rate) * 8000 * lanes * 97) continue;
        if (!best || rate < best) best = rate;
    }
    if (!seen || !best) return false;
    const uint32_t rate = currentKHz > best ? currentKHz : best;
    const uint64_t symbols = uint64_t(rate) * 1000;
    const uint64_t capacity = symbols * 8 * lanes;
    const uint32_t ln = 1u << 19, dn = 1u << 23;
    const uint64_t lm = (uint64_t(pixelHz) * ln + symbols / 2) / symbols;
    const uint64_t dm = (bits * dn + capacity / 2) / capacity;
    if (!lm || !dm || lm > 0xffffff || dm > 0xffffff) return false;
    out = {rate, uint32_t(lm), ln, uint32_t(dm), dn, rate != currentKHz};
    return true;
}
}
