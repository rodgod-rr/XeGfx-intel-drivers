// xeh264test: decode an Annex B H.264 file with xeh264dec and compare each picture with reference NV12 frames
// (video/tools/h264ref.swift). Pictures come in decoding order; with B-frames each one is matched against the
// reference frames near its position, and the best match counts.
//   xeh264test <in.h264> <ref.nv12> <width> <height> [-v]
#include "../src/xeh264dec.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) { perror(p); exit(1); } fclose(f); return b;
}
static double psnr(const uint8_t *a, const uint8_t *b, size_t n)
{
    double se = 0; for (size_t i = 0; i < n; i++) { const int d = a[i] - b[i]; se += d * d; }
    return se == 0 ? 99.0 : 10 * log10(255.0 * 255.0 * n / se);
}
int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "usage: xeh264test <in.h264> <ref.nv12> <width> <height> [-v]\n"); return 2; }
    const unsigned w = (unsigned)atoi(argv[3]), h = (unsigned)atoi(argv[4]);
    size_t n, rn; uint8_t *bs = slurp(argv[1], &n), *ref = slurp(argv[2], &rn);
    const size_t fsz = (size_t)w * h * 3 / 2; const int nref = (int)(rn / fsz);
    XeH264Dec d;
    if (xeh264dec_open(&d, w, h)) { fprintf(stderr, "open failed\n"); return 1; }
    d.verbose = argc > 5 && !strcmp(argv[5], "-v");
    uint8_t *pic = malloc(fsz);
    int got = 0, bad = 0; double worst = 99, sum = 0, ms = 0;
    size_t pos = 0; const uint8_t *nal; size_t len;
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int last = 0; ; ) {
        int r;
        if (h264_next_annexb(bs, n, &pos, &nal, &len)) r = xeh264dec_nal(&d, nal, len);
        else { r = xeh264dec_flush(&d); last = 1; }
        if (r < 0) { fprintf(stderr, "decode failed after %d pictures\n", got); return 1; }
        ms += d.engine_ms;
        while (xeh264dec_pop(&d)) {
            if (xeh264dec_read_nv12(&d, d.cur_surf, pic, w, pic + (size_t)w * h, w, w, h)) { fprintf(stderr, "read failed\n"); return 1; }
            double best = 0; int bi = -1;
            for (int k = got - 8; k <= got + 8; k++) if (k >= 0 && k < nref) { const double p = psnr(pic, ref + (size_t)k * fsz, fsz); if (p > best) { best = p; bi = k; } }
            if (d.verbose) printf("picture %3d (surf %2d, POC %3d): best match reference %3d, PSNR %.2f dB\n", got, d.cur_surf, d.cur_top, bi, best);
            if (best < worst) worst = best;
            if (best < 40) bad++;
            sum += best; got++;
            xeh264dec_release(&d, d.cur_surf);
        }
        if (last) break;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const double wall = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    printf("%d pictures (reference has %d), mean PSNR %.2f dB, worst %.2f dB, %d below 40 dB; %.1f ms in all (%.2f ms/picture)\n",
           got, nref, got ? sum / got : 0, worst, bad, wall, got ? wall / got : 0);
    xeh264dec_close(&d);
    return got == nref && bad == 0 ? 0 : 1;
}
