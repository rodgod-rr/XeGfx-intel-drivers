// vp9parse: the VP9 uncompressed frame header (VP9 bitstream spec, section 6.2) and the state that carries over
// from frame to frame (reference sizes, loop filter deltas, segmentation features). The compressed header and the
// probability contexts are read by the hardware (Mesa ANV keeps the probability tables).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { VP9_REFS = 8, VP9_SEGMENTS = 8, VP9_SEG_FEATURES = 4 };

typedef struct {
    // per frame
    int profile, show_existing_frame, frame_to_show_map_idx;
    int frame_type, show_frame, error_resilient_mode, intra_only, reset_frame_context;
    int bit_depth, color_space, color_range, subsampling_x, subsampling_y;
    int width, height, render_width, render_height;
    int refresh_frame_flags, ref_frame_idx[3], ref_frame_sign_bias[4];
    int allow_high_precision_mv, interpolation_filter;   // Vulkan's StdVideoVP9InterpolationFilter numbering
    int refresh_frame_context, frame_parallel_decoding_mode, frame_context_idx;
    int lf_level, lf_sharpness, lf_delta_enabled, lf_delta_update, lf_update_ref, lf_update_mode;
    int base_q_idx, delta_q_y_dc, delta_q_uv_dc, delta_q_uv_ac;
    int seg_enabled, seg_update_map, seg_temporal_update, seg_update_data;
    uint8_t seg_tree_probs[7], seg_pred_probs[3];
    int tile_cols_log2, tile_rows_log2;
    int header_size_in_bytes;     // the compressed header
    size_t uncompressed_size;     // bytes of the uncompressed header (the compressed header starts there)

    // carried over between frames
    int lf_ref_deltas[4], lf_mode_deltas[2];
    int seg_abs_or_delta_update;
    uint8_t seg_feature_enabled[VP9_SEGMENTS];          // bit j = feature j
    int16_t seg_feature_data[VP9_SEGMENTS][VP9_SEG_FEATURES];
    int ref_width[VP9_REFS], ref_height[VP9_REFS];
    // the color configuration of the last key or intra-only frame (inter frames keep it)
    int cur_bit_depth, cur_color_space, cur_color_range, cur_ss_x, cur_ss_y;
    bool started;
} Vp9Hdr;

void vp9_init(Vp9Hdr *h);
// Parses one frame's uncompressed header (data = the frame, not a superframe). 0 on success, negative on error.
int  vp9_parse(Vp9Hdr *h, const uint8_t *data, size_t len);
// After the frame was decoded: the slots in refresh_frame_flags now hold a picture of this frame's size.
void vp9_refresh(Vp9Hdr *h);
// Splits a superframe: fills sizes[] (at most 8) and returns the frame count (1 for a plain frame, 0 on error).
int  vp9_superframe(const uint8_t *data, size_t len, size_t sizes[8]);
