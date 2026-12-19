// xevp9test: decodes a VP9 .ivf with xevp9dec and checks every shown frame against libvpx's .md5 file (MD5 of the
// frame as I420 at its own size; for 10-bit, 16-bit little-endian samples).
//   xevp9test <file.ivf> [file.md5] [-v]
#include "../src/xevp9dec.h"
#include <CommonCrypto/CommonDigest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (b && fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    fclose(f); return b;
}
static unsigned rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: xevp9test file.ivf [file.md5] [-v]\n"); return 2; }
    bool verbose = argc > 2 && !strcmp(argv[argc - 1], "-v");
    const char *md5p = argc > 2 && strcmp(argv[2], "-v") ? argv[2] : NULL;
    size_t n; uint8_t *ivf = slurp(argv[1], &n);
    if (!ivf || n < 32 || memcmp(ivf, "DKIF", 4) || memcmp(ivf + 8, "VP90", 4)) { fprintf(stderr, "not a VP9 .ivf\n"); return 2; }
    unsigned W = rd16(ivf + 12), H = rd16(ivf + 14);
    char (*want)[33] = NULL; int nwant = 0;
    if (md5p) {
        FILE *f = fopen(md5p, "r"); char line[512];
        if (!f) { fprintf(stderr, "no %s\n", md5p); return 2; }
        while (fgets(line, sizeof line, f)) { want = realloc(want, sizeof *want * (size_t)(nwant + 1)); memcpy(want[nwant], line, 32); want[nwant++][32] = 0; }
        fclose(f);
    }
    // the profile from the first frame's header; the session sized for the largest frame seen in the file (resize streams)
    int profile = ((ivf[32 + 12] >> 5) & 1) | ((ivf[32 + 12] >> 4) & 1) << 1;
    unsigned maxW = W, maxH = H;
    for (size_t o = 32; o + 12 <= n; ) {
        const size_t sz = rd32(ivf + o); o += 12;
        if (o + sz > n) break;
        Vp9Hdr t; vp9_init(&t);
        const uint8_t *fr = ivf + o;
        if (!vp9_parse(&t, fr, sz) && !t.show_existing_frame && t.frame_type == 0) {   // key frames: their size
            if ((unsigned)t.width > maxW) maxW = (unsigned)t.width;
            if ((unsigned)t.height > maxH) maxH = (unsigned)t.height;
        }
        o += sz;
    }
    if (maxW < 1920 && getenv("XEVP9_BIG")) { maxW = 1920; maxH = 1088; }
    XeVp9Dec d;
    if (xevp9dec_open(&d, profile, maxW < 64 ? 64 : maxW, maxH < 64 ? 64 : maxH)) { fprintf(stderr, "open failed\n"); return 1; }
    d.verbose = verbose;
    const unsigned b = profile == 2 ? 2 : 1;
    uint8_t *y = malloc((size_t)maxW * maxH * b + 64), *uv = malloc((size_t)maxW * maxH * b + 64);
    uint8_t *i420 = malloc((size_t)maxW * maxH * 3 * b + 64);
    int shown = 0, bad = 0, fails = 0; double ms = 0;
    for (size_t o = 32; o + 12 <= n; ) {
        const size_t sz = rd32(ivf + o); o += 12;
        if (o + sz > n) break;
        int r = xevp9dec_sample(&d, ivf + o, sz);
        o += sz;
        if (r < 0) { fails++; if (fails > 3) break; continue; }
        ms += d.engine_ms;
        while (xevp9dec_pop(&d)) {
            const unsigned w = (unsigned)d.cur_w, h = (unsigned)d.cur_h, cw = (w + 1) / 2, ch = (h + 1) / 2;
            if (xevp9dec_read(&d, d.cur_surf, y, (size_t)w * b, uv, (size_t)cw * 2 * b, w, h)) { fails++; xevp9dec_release(&d, d.cur_surf); continue; }
            xevp9dec_release(&d, d.cur_surf);
            // I420: Y, then U and V split from the interleaved plane; 10-bit samples moved from the top bits down
            size_t k = 0;
            uint8_t *U = i420 + (size_t)w * h * b, *V = U + (size_t)cw * ch * b;
            if (b == 1) {
                memcpy(i420, y, (size_t)w * h);
                for (unsigned r2 = 0; r2 < ch; r2++) for (unsigned c = 0; c < cw; c++, k++) { U[k] = uv[r2 * cw * 2 + 2 * c]; V[k] = uv[r2 * cw * 2 + 2 * c + 1]; }
            } else {
                uint16_t *Y16 = (uint16_t *)i420, *U16 = (uint16_t *)U, *V16 = (uint16_t *)V; const uint16_t *s = (const uint16_t *)y, *t = (const uint16_t *)uv;
                for (size_t i = 0; i < (size_t)w * h; i++) Y16[i] = s[i] >> 6;
                for (unsigned r2 = 0; r2 < ch; r2++) for (unsigned c = 0; c < cw; c++, k++) { U16[k] = t[r2 * cw * 2 + 2 * c] >> 6; V16[k] = t[r2 * cw * 2 + 2 * c + 1] >> 6; }
            }
            unsigned char dg[16]; CC_MD5(i420, (CC_LONG)(((size_t)w * h + 2 * (size_t)cw * ch) * b), dg);
            char hex[33]; for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", dg[i]);
            const bool ok = shown < nwant && !strcmp(hex, want[shown]);
            if (md5p && !ok) { bad++; if (bad <= 5) printf("frame %d (%ux%u): %s, want %s\n", shown + 1, w, h, hex, shown < nwant ? want[shown] : "(none)"); }
            shown++;
        }
    }
    printf("%s: %d frames shown, %d of %d MD5 match, %d decode failures, engine %.2f ms/frame\n", argv[1], shown,
           md5p ? shown - bad : 0, nwant, fails, shown ? ms / shown : 0.0);
    xevp9dec_close(&d);
    return (fails || bad || (md5p && shown != nwant)) ? 1 : 0;
}
