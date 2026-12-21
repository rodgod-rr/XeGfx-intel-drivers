// xehevctest: decodes an Annex B HEVC file with xehevcdec and checks each output picture against reference frames
// (tools/hevcref.swift: NV12 or P010, display order). Pictures come in decoding order, so each is looked for among
// the references near its place (exact match), as xevttest does.
//   xehevctest <in.h265> <ref.yuv> <width> <height> [10bit] [-v]
#include "../src/xehevcdec.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) { perror(p); exit(2); } fclose(f); return b;
}
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "usage: xehevctest <in.h265> <ref.yuv> <width> <height> [10bit] [-v]\n"); return 2; }
    const unsigned W = (unsigned)atoi(argv[3]), H = (unsigned)atoi(argv[4]);
    bool ten = false, verbose = false;
    for (int i = 5; i < argc; i++) { if (!strcmp(argv[i], "10bit")) ten = true; if (!strcmp(argv[i], "-v")) verbose = true; }
    const size_t b = ten ? 2 : 1, ysz = (size_t)W * H * b, csz = (size_t)(W + 1) / 2 * 2 * ((H + 1) / 2) * b, fsz = ysz + csz;
    size_t n, rn; uint8_t *bs = slurp(argv[1], &n), *ref = slurp(argv[2], &rn);
    const int nref = (int)(rn / fsz);
    XeHevcDec *d = calloc(1, sizeof *d);
    if (xehevcdec_open(d, ten ? 10 : 8, W, H)) { fprintf(stderr, "open failed\n"); return 1; }
    d->verbose = verbose;
    uint8_t *pic = malloc(fsz);
    int got = 0, exact = 0, errs = 0; double worst = 99, eng = 0;
    const double t0 = now_ms();
    size_t pos = 0; const uint8_t *nal; size_t len;
    for (bool more = true; more; ) {
        more = hevc_next_annexb(bs, n, &pos, &nal, &len);
        const int r = more ? xehevcdec_nal(d, nal, len) : xehevcdec_flush(d);
        if (r < 0) { errs++; if (errs > 5) break; }
        eng += r > 0 ? d->engine_ms : 0;
        while (xehevcdec_pop(d)) {
            if ((unsigned)d->cur_w != W || (unsigned)d->cur_h != H) { fprintf(stderr, "picture %dx%d, expected %ux%u\n", d->cur_w, d->cur_h, W, H); errs++; }
            else if (xehevcdec_read(d, d->cur_surf, pic, W * b, pic + ysz, (W + 1) / 2 * 2 * b, W, H)) errs++;
            else {
                int hit = -1; double best = 0; int bestk = -1;
                for (int k = got - 16; k <= got + 16 && hit < 0; k++) if (k >= 0 && k < nref && !memcmp(pic, ref + (size_t)k * fsz, fsz)) hit = k;
                for (int k = got - 16; k <= got + 16 && hit < 0; k++) {
                    if (k < 0 || k >= nref) continue;
                    const uint8_t *rf = ref + (size_t)k * fsz;
                    double se = 0; size_t cnt = fsz / b;
                    for (size_t i = 0; i < cnt; i++) { const int a = b == 2 ? (pic[2 * i] | pic[2 * i + 1] << 8) >> 6 : pic[i];
                        const int c = b == 2 ? (rf[2 * i] | rf[2 * i + 1] << 8) >> 6 : rf[i]; se += (double)(a - c) * (a - c); }
                    const double mx = b == 2 ? 1023.0 : 255.0, p = se == 0 ? 99 : 10 * log10(mx * mx * (double)cnt / se);
                    if (p > best) { best = p; bestk = k; }
                }
                if (hit >= 0) exact++;
                else { if (best < worst) worst = best; printf("picture %d (POC %d): no exact match, best PSNR %.2f dB (reference %d)\n", got, d->cur_poc, best, bestk); }
            }
            xehevcdec_release(d, d->cur_surf);
            got++;
        }
    }
    const double ms = now_ms() - t0;
    printf("%d pictures (reference %d), %d bit-exact, %d errors%s; engine %.2f ms/picture, %.2f ms/picture in all\n", got, nref, exact, errs,
           exact == got ? "" : " (see worst PSNR above)", got ? eng / got : 0, got ? ms / got : 0);
    xehevcdec_close(d);
    return got == nref && exact == got && !errs ? 0 : 1;
}
