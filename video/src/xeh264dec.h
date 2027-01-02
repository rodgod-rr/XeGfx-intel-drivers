// xeh264dec: H.264 decoding on the Intel GPU's video engine through Vulkan Video (Mesa ANV).
// The picture management (reference marking, picture order count, field pairs, output) is NullMoth's NVDEC decoder
// (vendor/nvenc/src/dec.c, from mickys/nvenc, MIT); the hardware side is vkCmdDecodeVideoKHR instead of NVDEC methods.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "h264parse.h"

enum { XEDEC_SURFACES = 17 };
typedef struct {
    int surf, frame_num, long_term_frame_idx, top_poc, bot_poc, ref, mark[2];
    bool fields, nonexist;
} XeDecRef;
typedef struct { int surf, top, bot, w, h; } XeDecOut;
typedef struct XeVk XeVk;   // the Vulkan side (xeh264dec.c)

typedef struct {
    XeVk *vk;
    unsigned maxW, maxH;
    bool busy[XEDEC_SURFACES];
    int x0[XEDEC_SURFACES], y0[XEDEC_SURFACES];
    XeDecRef dpb[16]; int ndpb;
    H264Params params; H264PocState poc;
    bool recovery;                  // a recovery point was announced: the next picture may start the stream
    bool params_dirty;              // an SPS or PPS changed: new session parameters before the next picture
    int max_long_term_frame_idx, prev_ref_frame_num, last_ref_surf, last_top, last_bot;
    struct { bool valid; int surf, par, frame_num, ref, top, bot, w, h; } fld;
    XeDecOut out[4]; int nout;
    int cur_surf, cur_top, cur_bot, cur_w, cur_h;
    double engine_ms;
    bool verbose;
    uint8_t *au; size_t auCap, auN; uint32_t auOff[1024]; int auSlices; H264Slice auFirst, auLast;
} XeH264Dec;

// 0 on success. maxW / maxH: the largest coded size the session will see (multiples of 16 are used).
extern void (*xeh264dec_log)(const char *msg);   // where the decoder's errors go (NULL: stderr)
int  xeh264dec_open(XeH264Dec *d, unsigned maxW, unsigned maxH);
void xeh264dec_close(XeH264Dec *d);
// One NAL unit without its start code. Returns the number of pictures completed (popped with xeh264dec_pop), or -1.
int  xeh264dec_nal(XeH264Dec *d, const uint8_t *nal, size_t len);
int  xeh264dec_flush(XeH264Dec *d);
// The oldest completed picture into cur_*; false when none is waiting. Pictures come in decoding order.
bool xeh264dec_pop(XeH264Dec *d);
// The caller is done with a surface it popped.
void xeh264dec_release(XeH264Dec *d, int surf);
// The cropped picture of a surface as NV12 (w x h luma, w x h/2 interleaved chroma).
int  xeh264dec_read_nv12(XeH264Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h);
