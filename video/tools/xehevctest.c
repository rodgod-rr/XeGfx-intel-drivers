// xehevctest: decodes an Annex B HEVC file with xehevcdec and checks each output picture against reference frames
// (tools/hevcref.swift: NV12 or P010, display order). Pictures come in decoding order, so each is looked for among
// the references near its place (exact match), as xevttest does.
//   xehevctest <in.h265> <ref.yuv> <width> <height> [10bit] [-v]
#include "../src/xehevcdec.h"
#include <math.h>
#include <CommonCrypto/CommonDigest.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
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

// JCT-VC conformance: the MD5 of the whole decoded YUV file (I420 cropped, display order; 16-bit LE above 8 bits).
// Display order from decode order: a picture with POC 0 after the first starts a new coded video sequence.
typedef struct { long key; uint8_t *data; size_t n; } Pic;
static int cmp_pic(const void *a, const void *b) { const long x = ((const Pic *)a)->key, y = ((const Pic *)b)->key; return x < y ? -1 : x > y; }
static int md5_mode(const char *in, const char *md5p, bool ten, bool verbose)
{
    size_t n, mn; uint8_t *bs = slurp(in, &n), *m = slurp(md5p, &mn);
    if (!bs || !m || mn < 32) { fprintf(stderr, "cannot read %s or %s\n", in, md5p); return 2; }
    XeHevcDec *d = calloc(1, sizeof *d);
    if (xehevcdec_open(d, ten ? 10 : 8, 1920, 1088)) { fprintf(stderr, "open failed\n"); return 1; }
    d->verbose = verbose;
    const size_t b = ten ? 2 : 1;
    uint8_t *y = malloc(1920 * 1088 * 2), *uv = malloc(1920 * 1088 * 2);
    Pic *pics = NULL; int np = 0, cvs = 0, errs = 0;
    size_t pos = 0; const uint8_t *nal; size_t len;
    for (bool more = true; more; ) {
        more = hevc_next_annexb(bs, n, &pos, &nal, &len);
        const int r = more ? xehevcdec_nal(d, nal, len) : xehevcdec_flush(d);
        if (r < 0) { errs++; if (errs > 5) break; }
        while (xehevcdec_pop(d)) {
            const unsigned w = (unsigned)d->cur_w, h = (unsigned)d->cur_h, cw = (w + 1) / 2, ch = (h + 1) / 2;
            if (np && d->cur_poc == 0) cvs++;
            if (xehevcdec_read(d, d->cur_surf, y, w * b, uv, cw * 2 * b, w, h)) { errs++; xehevcdec_release(d, d->cur_surf); continue; }
            xehevcdec_release(d, d->cur_surf);
            const size_t fs = ((size_t)w * h + 2 * (size_t)cw * ch) * b; uint8_t *f = malloc(fs), *U = f + (size_t)w * h * b, *V = U + (size_t)cw * ch * b;
            if (b == 1) { memcpy(f, y, (size_t)w * h); for (size_t i = 0; i < (size_t)cw * ch; i++) { U[i] = uv[2 * i]; V[i] = uv[2 * i + 1]; } }
            else { const uint16_t *s = (const uint16_t *)y, *t = (const uint16_t *)uv;
                for (size_t i = 0; i < (size_t)w * h; i++) ((uint16_t *)f)[i] = s[i] >> 6;
                for (size_t i = 0; i < (size_t)cw * ch; i++) { ((uint16_t *)U)[i] = t[2 * i] >> 6; ((uint16_t *)V)[i] = t[2 * i + 1] >> 6; } }
            pics = realloc(pics, sizeof *pics * (size_t)(np + 1)); pics[np++] = (Pic){ (long)cvs * 1000000 + d->cur_poc + 500000, f, fs };
        }
    }
    qsort(pics, (size_t)np, sizeof *pics, cmp_pic);
    CC_MD5_CTX c; CC_MD5_Init(&c);
    for (int i = 0; i < np; i++) CC_MD5_Update(&c, pics[i].data, (CC_LONG)pics[i].n);
    unsigned char dg[16]; CC_MD5_Final(dg, &c);
    char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", dg[i]);
    const bool ok = !strncmp(hex, (const char *)m, 32);
    printf("%s: %d pictures (%d sequences), %ux%u, MD5 %s %s, %d errors\n", in, np, cvs + 1, (unsigned)d->cur_w, (unsigned)d->cur_h, hex,
           ok ? "MATCHES" : "differs", errs);
    xehevcdec_close(d);
    return ok && !errs ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strlen(argv[2]) > 4 && !strcmp(argv[2] + strlen(argv[2]) - 4, ".md5"))
        return md5_mode(argv[1], argv[2], argc > 3 && !strcmp(argv[3], "10bit"), argc > 3 && !strcmp(argv[argc - 1], "-v"));
    if (argc < 5) { fprintf(stderr, "usage: xehevctest <in.h265> <ref.yuv> <width> <height> [10bit] [-v] | <in.h265> <file_yuv.md5> [10bit] [-v]\n"); return 2; }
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
