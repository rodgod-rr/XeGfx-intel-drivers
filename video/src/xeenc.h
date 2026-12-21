// xeenc: H.264 (High) and HEVC (Main, Main10) encoding on the Intel GPU through Vulkan Video (Mesa ANV: VDENC, with the
// HuC's rate control). One picture in, one access unit out (Annex B), no reordering: IDR and P pictures, one reference.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { XEENC_H264, XEENC_HEVC } XeEncCodec;
typedef enum { XEENC_CQP, XEENC_CBR, XEENC_VBR } XeEncRc;
typedef struct {
    XeEncCodec codec;
    unsigned w, h;               // even
    int bitDepth;                // 8 (NV12) or 10 (P010, HEVC only)
    unsigned fpsNum, fpsDen;
    XeEncRc rc;
    int qp;                      // CQP: 10...51
    uint32_t bitrate, maxBitrate;   // bits per second (CBR and VBR)
    unsigned gop;                // pictures between IDRs; 0: only the first (and the ones asked for)
    uint8_t primaries, transfer, matrix;   // ITU-T H.273 codes, 2 = unspecified
    bool fullRange;
    int h264Profile;             // 66 (constrained) Baseline, 77 Main, 100 or 0: High
    bool cavlc;                  // H.264: CAVLC instead of CABAC (always so in Baseline)
} XeEncCfg;
typedef struct XeEnc XeEnc;

extern void (*xeenc_log)(const char *msg);   // where errors go (NULL: stderr)
XeEnc *xeenc_open(const XeEncCfg *c);        // NULL on failure
void   xeenc_close(XeEnc *e);
// The parameter sets, Annex B (VPS), SPS, PPS; valid until close.
const uint8_t *xeenc_headers(XeEnc *e, size_t *len);
// Encodes one picture. *out (valid until the next call) is the slice NAL, Annex B, without the parameter sets. 0 or -1.
int    xeenc_frame(XeEnc *e, const uint8_t *y, size_t ystride, const uint8_t *uv, size_t uvstride, bool forceIdr,
                   const uint8_t **out, size_t *len, bool *idr, double *ms);
// New rate and frame rate from the next picture on (CBR and VBR); 0 keeps a frame rate.
void   xeenc_set_rate(XeEnc *e, uint32_t bitrate, uint32_t maxBitrate, unsigned fpsNum, unsigned fpsDen);
