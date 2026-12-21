// xeenctest: encodes raw NV12 (or P010) frames with xeenc into an Annex B file.
//   xeenctest <h264|h264main|h264base|hevc|hevc10> <in.yuv> <width> <height> <out> <qp:N | cbr:kbit | vbr:kbit:maxkbit> [frames] [gop]
#include "../src/xeenc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    if (argc < 7) { fprintf(stderr, "usage: xeenctest <h264|h264main|h264base|hevc|hevc10> <in.yuv> <w> <h> <out> <qp:N|cbr:k|vbr:k:maxk> [frames] [gop]\n"); return 2; }
    XeEncCfg c = { .codec = strncmp(argv[1], "h264", 4) ? XEENC_HEVC : XEENC_H264, .w = (unsigned)atoi(argv[3]), .h = (unsigned)atoi(argv[4]),
        .bitDepth = strcmp(argv[1], "hevc10") ? 8 : 10, .fpsNum = 30, .fpsDen = 1, .gop = argc > 8 ? (unsigned)atoi(argv[8]) : 60, .primaries = 1, .transfer = 1, .matrix = 1 };
    if (!strcmp(argv[1], "h264base")) c.h264Profile = 66;
    if (!strcmp(argv[1], "h264main")) c.h264Profile = 77;
    unsigned a = 0, b = 0;
    if (sscanf(argv[6], "qp:%u", &a) == 1) { c.rc = XEENC_CQP; c.qp = (int)a; }
    else if (sscanf(argv[6], "cbr:%u", &a) == 1) { c.rc = XEENC_CBR; c.bitrate = a * 1000; }
    else if (sscanf(argv[6], "vbr:%u:%u", &a, &b) == 2) { c.rc = XEENC_VBR; c.bitrate = a * 1000; c.maxBitrate = b * 1000; }
    FILE *f = fopen(argv[2], "rb"), *o = fopen(argv[5], "wb"); if (!f || !o) { perror("open"); return 1; }
    const size_t bps = c.bitDepth == 10 ? 2 : 1, st = c.w * bps, fsz = st * c.h * 3 / 2; uint8_t *pic = malloc(fsz);
    XeEnc *e = xeenc_open(&c); if (!e) return 1;
    size_t hl; const uint8_t *h = xeenc_headers(e, &hl);
    int n = 0; const int max = argc > 7 ? atoi(argv[7]) : 1 << 30; double tot = 0, worst = 0; size_t bytes = 0;
    while (n < max && fread(pic, 1, fsz, f) == fsz) {
        const uint8_t *out; size_t len; bool idr; double ms;
        if (xeenc_frame(e, pic, st, pic + st * c.h, st, false, &out, &len, &idr, &ms)) { fprintf(stderr, "frame %d failed\n", n); return 1; }
        if (idr) fwrite(h, 1, hl, o);
        fwrite(out, 1, len, o); bytes += len; if (n) { tot += ms; if (ms > worst) worst = ms; } n++;
        if (getenv("V")) printf("%4d %s %zu bytes %.2f ms, starts %02x%02x%02x%02x%02x\n", n - 1, idr ? "IDR" : "P  ", len, ms, out[0], out[1], out[2], out[3], out[4]);
    }
    printf("%d pictures, %.0f kbit/s at 30/s, %.2f ms/picture (worst %.2f)\n", n, n ? bytes * 8.0 * 30 / n / 1000 : 0, n > 1 ? tot / (n - 1) : 0, worst);
    xeenc_close(e); fclose(o); return 0;
}
