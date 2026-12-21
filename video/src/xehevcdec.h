// xehevcdec: HEVC (Main and Main 10, 4:2:0) on the Intel GPU's video engine through Vulkan Video (Mesa ANV,
// VK_KHR_video_decode_h265; ANV has the HuC firmware read the slice headers). The picture management (picture order
// count, reference picture set, RASL handling) is NullMoth's NVDEC HEVC decoder (vendor/nvenc/src/hevcdec.c, from
// mickys/nvenc, MIT); src/hevcparse.c is copied from there. Pictures come out in decoding order, as VideoToolbox's
// decoders emit them (the client reorders by presentation time).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hevcparse.h"
#include "xevk.h"

enum { XEHEVC_SURFACES = 16 };   // ANV's HEVC DPB has 16 slots: up to 15 references and the picture being decoded
typedef struct { int surf, poc, w, h, x0, y0; } XeHevcOut;

typedef struct {
    XeVkVid vk; bool opened;
    int bit_depth;
    int poc[XEHEVC_SURFACES];
    int ref[XEHEVC_SURFACES];          // 0 unused for reference, 1 short-term, 2 long-term
    bool busy[XEHEVC_SURFACES];        // popped and not yet released by the caller
    HevcParams params; HevcPocState pocst;
    bool params_dirty, first_pic, after_eos, skip_rasl;
    XeHevcOut out[4]; int nout;
    int cur_surf, cur_poc, cur_w, cur_h, cur_x0, cur_y0;   // the picture xehevcdec_pop returned (x0, y0: crop offset)
    double engine_ms;
    bool verbose;
    uint8_t *au; size_t auCap, auN; uint32_t auOff[600]; int auSlices; HevcSlice auFirst;
} XeHevcDec;

extern void (*xehevcdec_log)(const char *msg);   // where the decoder's errors go (NULL: stderr)
// 0 on success. bit_depth 8 or 10; maxW / maxH: the largest coded size the session will see.
int  xehevcdec_open(XeHevcDec *d, int bit_depth, unsigned maxW, unsigned maxH);
void xehevcdec_close(XeHevcDec *d);
// One NAL unit without its start code. Returns the number of pictures completed (popped with xehevcdec_pop), or -1.
int  xehevcdec_nal(XeHevcDec *d, const uint8_t *nal, size_t len);
int  xehevcdec_flush(XeHevcDec *d);
bool xehevcdec_pop(XeHevcDec *d);
void xehevcdec_release(XeHevcDec *d, int surf);
// The cropped picture of a surface: NV12, or P010 for 10-bit.
int  xehevcdec_read(XeHevcDec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h);
