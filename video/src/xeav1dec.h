// xeav1dec: AV1 (Main profile: 4:2:0, 8 and 10 bits) on the Intel GPU's video engine through Vulkan Video (Mesa ANV,
// VK_KHR_video_decode_av1). src/av1parse.c (NullMoth's, from mickys/nvenc, MIT) reads the sequence and frame headers and
// the tile groups and keeps the state carried between frames; the frame handling (reference slots, show_existing_frame,
// frames whose references were never decoded) follows NullMoth's NVDEC decoder (vendor/nvenc/src/av1dec.c). ANV keeps
// the CDF tables, segment maps and motion fields per DPB slot. Film grain is not applied: before Xe2 ANV has no film
// grain synthesis (frames that ask for it come out without grain).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "av1parse.h"
#include "xevk.h"

enum { XEAV1_SURFACES = 9 };    // ANV's AV1 DPB: the eight reference slots and the frame being decoded
typedef struct { int surf, w, h; } XeAv1Out;
typedef struct {
    int w, h, frame_type, order_hint, saved_order_hints[8], sign_bias, disable_frame_end_update_cdf, seg_enabled;
} XeAv1Surf;

typedef struct {
    XeVkVid vk; bool opened;
    int bit_depth; unsigned maxW, maxH;
    Av1State st; bool have_seq, seq_dirty;
    int ref[8];                       // surface in each reference slot, -1 = empty
    bool busy[XEAV1_SURFACES];        // popped and not yet released by the caller
    XeAv1Surf sf[XEAV1_SURFACES];
    Av1Frame f; bool have_hdr;
    uint8_t *bs; size_t bsCap, bsN; int ntiles;
    uint32_t tileOff[AV1_MAX_TILES], tileSize[AV1_MAX_TILES];
    XeAv1Out out[4]; int nout;
    int cur_surf, cur_w, cur_h;
    unsigned nskipped, ngrain;
    double engine_ms;
    bool verbose;
} XeAv1Dec;

extern void (*xeav1dec_log)(const char *msg);   // where the decoder's errors go (NULL: stderr)
// 0 on success. bit_depth 8 or 10; maxW / maxH: the largest frame the session will see.
int  xeav1dec_open(XeAv1Dec *d, int bit_depth, unsigned maxW, unsigned maxH);
void xeav1dec_close(XeAv1Dec *d);
// One temporal unit (a container sample: OBUs with size fields). Returns the number of frames to show (popped with
// xeav1dec_pop), or -1.
int  xeav1dec_tu(XeAv1Dec *d, const uint8_t *buf, size_t n);
bool xeav1dec_pop(XeAv1Dec *d);
void xeav1dec_release(XeAv1Dec *d, int surf);
// The w x h frame of a surface: NV12, or P010 for 10-bit.
int  xeav1dec_read(XeAv1Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h);
