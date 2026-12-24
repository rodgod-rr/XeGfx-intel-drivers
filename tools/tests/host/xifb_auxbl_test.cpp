// xifb_auxbl.h against a panel made of an array: which way it picks, what it writes, and a panel that lost its power.
#include "xifb_auxbl.h"
#include <cstdio>
#include <cstring>
struct Sink {
    uint8_t r[0x800] = {}; bool shy = false, split = false, dead = false, lit = true; unsigned writes = 0, dark = 0, waited = 0;
    bool intel() const { return r[0x300] == 0 && r[0x301] == 0xaa && r[0x302] == 1; }
    bool rd(uint32_t a, uint8_t *v) { if (dead) return false; *v = shy && !intel() && a >= 0x340 && a < 0x35c ? 0 : r[a]; return true; }
    bool wr(uint32_t a, const uint8_t *b, int n) { writes++; if (!lit) dark++; if (dead || (split && n > 1)) return false; memcpy(r + a, b, n); return true; }
    void ms(unsigned n) { waited += n; }
    void off() { memset(r + 0x300, 0, 3); r[0x344] = 0; memset(r + 0x34a, 0, 14); r[0x720] = r[0x721] = r[0x722] = r[0x723] = 0; }
    unsigned nits() const { return r[0x355] << 8 | r[0x354]; }
};
static int bad; static void ok(bool c, const char *w) { if (!c) { bad++; printf("FAIL: %s\n", w); } }
static void edid(uint8_t *e, int peak, int avg) { memset(e, 0, 256); e[126] = 1; uint8_t *x = e + 128; x[0] = 2; x[1] = 3; x[2] = 4 + 3 + 7; x[4] = 0x22; x[7] = 0xe6; x[8] = 6; x[9] = 5; x[10] = 1; x[11] = peak; x[12] = avg; x[13] = 0; }
int main() {
    uint8_t e[256];
    edid(e, 0x74, 0x60); ok(xifbEdidNits(e, 256) == 400, "SDC4161: 400 nits on a full screen");
    edid(e, 0x74, 0); ok(xifbEdidNits(e, 256) == 616, "no average: the peak");
    edid(e, 0, 0); ok(!xifbEdidNits(e, 256), "no codes"); ok(!xifbEdidNits(e, 128), "no extension");
    { uint8_t z[256]; memset(z, 0xff, 256); z[128] = 2; z[130] = 127; ok(!xifbEdidNits(z, 256), "garbage"); }
    edid(e, 0x74, 0x60);
    for (int split = 0; split < 2; split++) {                    // Intel's way, both claimed, hidden until the hello
        Sink s; s.shy = true; s.split = split; s.r[0x340] = 1; s.r[0x341] = 0x10; s.r[0x342] = 1; s.r[0x702] = 6; s.r[0x724] = 10; XifbAuxBl b;
        ok(b.probe(s, e, 256) && b.kind == XifbAuxBl::NITS && b.max == 400 && b.level == 250, "nits first"); if (split) continue;
        ok(b.on(s, b.level) && (s.r[0x344] & 0x10) && s.nits() == 250 && s.r[0x34c] == 0x90 && s.r[0x34d] == 1, "turned on");
        ok(b.set(s, 1000) && s.nits() == 400 && !s.r[0x356] && !s.r[0x357], "never above the range"); s.off(); s.r[0x344] = 0;
        ok(b.on(s, 123) && s.intel() && (s.r[0x344] & 0x10) && s.nits() == 123, "after the panel lost its power");
        ok(!s.r[0x722] && !s.r[0x720], "VESA's registers left alone");
    }
    { Sink s; s.split = true; s.r[0x340] = 1; s.r[0x341] = 0x10; s.r[0x342] = 1; XifbAuxBl b; b.probe(s, e, 256); ok(b.set(s, 300) && s.nits() == 300, "byte by byte when four are refused"); }
    { Sink s; s.r[0x340] = 1; s.r[0x341] = 0x10; s.r[0x342] = 1; s.r[0x344] = 0x10; s.r[0x354] = 77; XifbAuxBl b; b.probe(s, e, 256); ok(b.level == 77, "the firmware's own level kept"); }
    { Sink s; s.r[0x340] = 1; s.r[0x341] = 0x10; s.r[0x342] = 0; XifbAuxBl b; ok(!b.probe(s, e, 256), "nits only for HDR: not ours"); }
    { Sink s; s.r[0x340] = 1; s.r[0x341] = 0x10; s.r[0x342] = 1; s.r[0x702] = 2; XifbAuxBl b; ok(b.probe(s, e, 128) && b.kind == XifbAuxBl::VESA, "no range in the EDID: VESA before a guess"); s.r[0x702] = 0; ok(b.probe(s, e, 128) && b.kind == XifbAuxBl::NITS && b.max == 400, "or the guess"); }
    { Sink s; s.r[0x701] = 4; s.r[0x702] = 6; s.r[0x724] = 10; XifbAuxBl b; ok(b.probe(s, e, 256) && b.kind == XifbAuxBl::VESA && b.max == 1023 && b.level == 1023, "VESA, 10 bits");
      ok(b.on(s, 700) && s.r[0x721] == 2 && s.r[0x720] == 1 && (s.r[0x722] << 8 | s.r[0x723]) == 700, "VESA on"); ok(b.set(s, 0) && !s.r[0x720], "0 puts it out"); ok(b.set(s, 5) && s.r[0x720] == 1, "and back"); }
    { Sink s; s.r[0x702] = 2; s.r[0x724] = 12; XifbAuxBl b; ok(b.probe(s, e, 256) && b.max == 255, "one level byte"); ok(b.on(s, 200) && s.r[0x722] == 200 && !s.r[0x723] && !s.r[0x720], "no enable bit of its own"); }
    { Sink s; s.r[0x702] = 5; XifbAuxBl b; ok(!b.probe(s, e, 256), "bit 2 alone (two bytes, but no AUX level) is not enough"); }
    { Sink s; s.dead = true; XifbAuxBl b; ok(!b.probe(s, e, 256), "no answer"); ok(!b.set(s, 5) && !b.on(s, 5), "nothing without a way"); ok(s.waited <= 250, "and not for long"); }
    { Sink s; XifbAuxBl b; ok(!b.probe(s, e, 256), "an ordinary panel"); }
    puts(bad ? "xifb_auxbl: FAILED" : "xifb_auxbl: ok"); return bad != 0;
}
