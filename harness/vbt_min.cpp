// c++ -I kexts/XeGfxIntelFB harness/vbt_min.cpp -o vbt_min && ./vbt_min vbt.bin : the brightness floor XeGfxIntelFB would use
#include <stdio.h>
#include <vector>
#include "xifb_vbt.h"
int main(int c, char **a)
{
    FILE *f = c > 1 ? fopen(a[1], "rb") : nullptr; if (!f) return 1;
    std::vector<uint8_t> d(1 << 20); d.resize(fread(d.data(), 1, d.size(), f)); fclose(f);
    printf("min brightness %d of 255\n", xifbVbtMinBrightness(d.data(), d.size()));
    for (size_t n = 0; n <= d.size(); n += 7) { std::vector<uint8_t> t(d.begin(), d.begin() + n); (void)xifbVbtMinBrightness(t.data(), n); }   // truncated tables
    for (unsigned s = 1; s <= 20000; s++) { auto t = d; unsigned r = s; for (int i = 0; i < 12; i++) { r = r * 1103515245u + 12345u; t[(r >> 8) % t.size()] = (uint8_t)(r >> 3); } (void)xifbVbtMinBrightness(t.data(), t.size()); }
    puts("damaged tables: no read outside the buffer"); return 0;
}
