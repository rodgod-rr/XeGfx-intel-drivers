// host test of kexts/XeGfxIntelFB/xefb_colour.h:  cc -o /tmp/t tools/test_xefb_colour.c -lm && /tmp/t
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kexts/XeGfxIntelFB/xefb_colour.h"
static uint32_t b(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double dec(uint32_t c) {      // what the hardware makes of a coefficient
    static const double s[8] = { 1, .5, .25, .125, 0, 0, 4, 2 };
    const double v = ((c >> 3) & 0x1ff) / 512.0 * s[(c >> 12) & 7]; return c & 0x8000 ? -v : v; }
int main(void) {
    assert(xefb_csc_coeff(b(1)) == 0x7800); assert(!xefb_csc_coeff(b(0))); assert(!xefb_csc_coeff(b(-0.0f)));
    double worst = 0;
    for (int i = -39999; i < 40000; i++) { const float f = i / 10000.f; const double e = fabs(dec(xefb_csc_coeff(b(f))) - f);
        const double lim = fabs(f) < 1 ? 1.01 / 512 : fabs(f) < 2 ? 2.01 / 512 : 4.01 / 512;
        if (e > lim) { printf("coef %f -> %04x %f\n", f, xefb_csc_coeff(b(f)), dec(xefb_csc_coeff(b(f)))); return 1; } if (e > worst) worst = e; }
    for (int i = -30000; i <= 30000; i++) { const float f = i / 7000.f; assert(llabs(xefb_fix(b(f), 16) - llround((double)f * 65536)) <= 1); }
    assert(xefb_fix(0x7f800000, 16) == 1ll << 40 && xefb_fix(0xff800000, 16) == -(1ll << 40) && !xefb_fix(1, 16) && !xefb_fix(b(1e-30f), 16));
    assert(xefb_csc_off(b(0.5f)) == 0x800 && xefb_csc_off(b(-0.5f)) == 0x1800);
    static uint32_t t[XEFB_LUT_MAX][3]; const uint32_t ns[] = { 2, 256, 512, 513, 1024, 1025 };
    for (unsigned k = 0; k < 6; k++) { const uint32_t n = ns[k];
        for (uint32_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) t[i][c] = b((float)i / (n - 1));
        for (uint32_t i = 0; i < 1024; i++) if (xefb_lut10(t, n, i) != (i << 20 | i << 10 | i)) { printf("n %u i %u: %08x\n", n, i, xefb_lut10(t, n, i)); return 1; }
        for (uint32_t i = 0; i < 33; i++) assert(abs((int)xefb_lut_at(t, n, 1, i, 33) - (int)(i * 2048)) <= 1);
        for (uint32_t i = 0; i < 129; i++) assert(abs((int)xefb_lut_at(t, n, 1, i, 129) - (int)(i * 512)) <= 1);
        for (uint32_t i = 0; i < n; i++) for (int c = 0; c < 3; c++) t[i][c] = b(1 - (float)i / (n - 1));     // falling
        for (uint32_t i = 0; i < 1024; i++) assert(abs((int)(xefb_lut10(t, n, i) & 1023) - (int)(1023 - i)) <= 1); }
    for (int c = 0; c < 3; c++) { t[0][c] = b(-3); t[1][c] = b(9); }
    assert(xefb_lut10(t, 2, 0) == 0 && xefb_lut10(t, 2, 1023) == 0x3fffffff);
    // the last entry is 1.0 on both displays, and the longer table passes through the points of the shorter one
    assert(xefb_pre_entries(0) == 33 && xefb_pre_entries(1) == 129);
    for (uint32_t i = 0; i < 1024; i++) for (int c = 0; c < 3; c++) t[i][c] = b(powf(i / 1023.f, 2.2f));
    assert(xefb_lut_at(t, 1024, 1, 128, 129) == 65536 && xefb_lut_at(t, 1024, 1, 32, 33) == 65536);
    for (uint32_t i = 0; i < 33; i++) assert(xefb_lut_at(t, 1024, 1, i, 33) == xefb_lut_at(t, 1024, 1, i * 4, 129));
    uint32_t m[12] = { 0 }; m[0] = m[5] = m[10] = b(1); m[1] = b(-0.0f); assert(xefb_csc_identity(m)); m[3] = b(0.1f); assert(!xefb_csc_identity(m));
    printf("ok (worst coefficient error %.5f)\n", worst); return 0; }
