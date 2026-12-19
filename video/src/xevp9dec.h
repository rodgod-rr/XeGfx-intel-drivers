// xevp9dec: VP9 (profile 0, 8-bit, and profile 2, 10-bit; 4:2:0) on the Intel GPU's video engine through Vulkan Video
// (Mesa ANV, VK_KHR_video_decode_vp9). The application side: the uncompressed header (vp9parse), superframes, the eight
// reference slots, show_existing_frame and the state carried between frames. ANV keeps the probability contexts, the
// segment map and the previous motion vectors; the hardware reads the compressed header.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "vp9parse.h"

enum { XEVP9_SURFACES = 12 };   // 8 reference slots, the picture being decoded and pictures the caller still holds
typedef struct XeVp9Vk XeVp9Vk;
typedef struct { int surf, w, h; } XeVp9Out;

typedef struct {
    XeVp9Vk *vk;
    Vp9Hdr h;
    int profile, bit_depth;          // of the session
    int ref_surf[VP9_REFS];          // surface in each reference slot, -1 = empty
    bool busy[XEVP9_SURFACES];       // popped and not yet released by the caller
    int last_w, last_h, last_show, last_intra;
    XeVp9Out out[8]; int nout;
    int cur_surf, cur_w, cur_h;      // the picture xevp9dec_pop returned
    double engine_ms;
    bool verbose;
} XeVp9Dec;

extern void (*xevp9dec_log)(const char *msg);   // where the decoder's errors go (NULL: stderr)
// 0 on success. profile 0 (8-bit) or 2 (10-bit); maxW / maxH: the largest frame the session will see.
int  xevp9dec_open(XeVp9Dec *d, int profile, unsigned maxW, unsigned maxH);
void xevp9dec_close(XeVp9Dec *d);
// One sample (a frame or a superframe). Returns the number of pictures to show (popped with xevp9dec_pop), or -1.
int  xevp9dec_sample(XeVp9Dec *d, const uint8_t *data, size_t len);
bool xevp9dec_pop(XeVp9Dec *d);
void xevp9dec_release(XeVp9Dec *d, int surf);
// The w x h picture of a surface: 8-bit NV12, or for 10-bit P010 (16-bit samples, value in the top 10 bits).
// Strides are in bytes; uv has (h+1)/2 rows of ((w+1)/2) interleaved pairs.
int  xevp9dec_read(XeVp9Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h);
