// vp9parse.c: the VP9 uncompressed header (see vp9parse.h). Section numbers are the VP9 bitstream specification's.
#include "vp9parse.h"
#include <string.h>

typedef struct { const uint8_t *p; size_t n, bit; bool over; } Br;
static int f(Br *b, int bits)
{
    int v = 0;
    for (int i = 0; i < bits; i++) {
        if (b->bit >= b->n * 8) { b->over = true; return 0; }
        v = (v << 1) | ((b->p[b->bit >> 3] >> (7 - (b->bit & 7))) & 1);
        b->bit++;
    }
    return v;
}
static int su(Br *b, int bits) { const int v = f(b, bits); return f(b, 1) ? -v : v; }   // 4.10.6
static int delta_q(Br *b) { return f(b, 1) ? su(b, 4) : 0; }
static uint8_t read_prob(Br *b) { return f(b, 1) ? (uint8_t)f(b, 8) : 255; }

// 7.2: what key frames, intra-only frames and error-resilient frames start from
static void setup_past_independence(Vp9Hdr *h)
{
    memset(h->seg_feature_enabled, 0, sizeof h->seg_feature_enabled);
    memset(h->seg_feature_data, 0, sizeof h->seg_feature_data);
    h->seg_abs_or_delta_update = 0;
    h->lf_ref_deltas[0] = 1; h->lf_ref_deltas[1] = 0; h->lf_ref_deltas[2] = -1; h->lf_ref_deltas[3] = -1;
    h->lf_mode_deltas[0] = h->lf_mode_deltas[1] = 0;
}

void vp9_init(Vp9Hdr *h)
{
    memset(h, 0, sizeof *h);
    setup_past_independence(h);
    h->cur_bit_depth = 8; h->cur_ss_x = h->cur_ss_y = 1;
}

static int color_config(Br *b, Vp9Hdr *h)   // 6.2.2
{
    h->cur_bit_depth = h->profile >= 2 ? (f(b, 1) ? 12 : 10) : 8;
    h->cur_color_space = f(b, 3);
    if (h->cur_color_space != 7) {   // not CS_RGB
        h->cur_color_range = f(b, 1);
        if (h->profile == 1 || h->profile == 3) {
            h->cur_ss_x = f(b, 1); h->cur_ss_y = f(b, 1);
            if (f(b, 1)) return -1;
        } else h->cur_ss_x = h->cur_ss_y = 1;
    } else {
        h->cur_color_range = 1;
        if (h->profile == 1 || h->profile == 3) { h->cur_ss_x = h->cur_ss_y = 0; if (f(b, 1)) return -1; }
        else return -1;   // RGB needs 4:4:4, which profiles 0 and 2 do not have
    }
    return 0;
}
static void frame_size(Br *b, Vp9Hdr *h) { h->width = f(b, 16) + 1; h->height = f(b, 16) + 1; }
static void render_size(Br *b, Vp9Hdr *h)
{
    if (f(b, 1)) { h->render_width = f(b, 16) + 1; h->render_height = f(b, 16) + 1; }
    else { h->render_width = h->width; h->render_height = h->height; }
}
static int sync_code(Br *b) { return f(b, 8) == 0x49 && f(b, 8) == 0x83 && f(b, 8) == 0x42 ? 0 : -1; }

int vp9_parse(Vp9Hdr *h, const uint8_t *data, size_t len)
{
    Br b = { data, len, 0, false };
    if (f(&b, 2) != 2) return -1;   // frame_marker
    const int lo = f(&b, 1), hi = f(&b, 1);
    h->profile = (hi << 1) + lo;
    if (h->profile == 3 && f(&b, 1)) return -1;
    h->show_existing_frame = f(&b, 1);
    if (h->show_existing_frame) {
        h->frame_to_show_map_idx = f(&b, 3);
        h->refresh_frame_flags = 0; h->lf_level = 0; h->header_size_in_bytes = 0;
        h->uncompressed_size = (b.bit + 7) >> 3;
        return b.over ? -2 : 0;
    }
    h->frame_type = f(&b, 1);          // 0 = KEY_FRAME
    memset(h->ref_frame_sign_bias, 0, sizeof h->ref_frame_sign_bias);
    h->show_frame = f(&b, 1);
    h->error_resilient_mode = f(&b, 1);
    h->intra_only = 0; h->reset_frame_context = 0;
    if (h->frame_type == 0) {
        if (sync_code(&b) || color_config(&b, h)) return -3;
        frame_size(&b, h); render_size(&b, h);
        h->refresh_frame_flags = 0xff;
    } else {
        h->intra_only = h->show_frame ? 0 : f(&b, 1);
        if (!h->intra_only && !h->started) return -4;   // an inter frame before any key or intra-only frame
        h->reset_frame_context = h->error_resilient_mode ? 0 : f(&b, 2);
        if (h->intra_only) {
            if (sync_code(&b)) return -3;
            if (h->profile > 0) { if (color_config(&b, h)) return -3; }
            else { h->cur_bit_depth = 8; h->cur_color_space = 1; h->cur_color_range = 0; h->cur_ss_x = h->cur_ss_y = 1; }
            h->refresh_frame_flags = f(&b, 8);
            frame_size(&b, h); render_size(&b, h);
        } else {
            h->refresh_frame_flags = f(&b, 8);
            for (int i = 0; i < 3; i++) { h->ref_frame_idx[i] = f(&b, 3); h->ref_frame_sign_bias[1 + i] = f(&b, 1); }
            int found = 0;   // frame_size_with_refs (6.2.6)
            for (int i = 0; i < 3 && !found; i++)
                if ((found = f(&b, 1))) { h->width = h->ref_width[h->ref_frame_idx[i]]; h->height = h->ref_height[h->ref_frame_idx[i]]; }
            if (!found) frame_size(&b, h);
            if (h->width <= 0 || h->height <= 0) return -5;
            render_size(&b, h);
            h->allow_high_precision_mv = f(&b, 1);
            static const int literal_to_type[4] = { 1, 0, 2, 3 };   // EIGHTTAP_SMOOTH, EIGHTTAP, EIGHTTAP_SHARP, BILINEAR
            h->interpolation_filter = f(&b, 1) ? 4 : literal_to_type[f(&b, 2)];
        }
    }
    h->bit_depth = h->cur_bit_depth; h->color_space = h->cur_color_space; h->color_range = h->cur_color_range;
    h->subsampling_x = h->cur_ss_x; h->subsampling_y = h->cur_ss_y;
    if (!h->error_resilient_mode) { h->refresh_frame_context = f(&b, 1); h->frame_parallel_decoding_mode = f(&b, 1); }
    else { h->refresh_frame_context = 0; h->frame_parallel_decoding_mode = 1; }
    h->frame_context_idx = f(&b, 2);
    if (h->frame_type == 0 || h->intra_only || h->error_resilient_mode) setup_past_independence(h);

    // loop_filter_params (6.2.8)
    h->lf_level = f(&b, 6); h->lf_sharpness = f(&b, 3);
    h->lf_delta_enabled = f(&b, 1); h->lf_delta_update = 0; h->lf_update_ref = h->lf_update_mode = 0;
    if (h->lf_delta_enabled && (h->lf_delta_update = f(&b, 1))) {
        for (int i = 0; i < 4; i++) if (f(&b, 1)) { h->lf_ref_deltas[i] = su(&b, 6); h->lf_update_ref |= 1 << i; }
        for (int i = 0; i < 2; i++) if (f(&b, 1)) { h->lf_mode_deltas[i] = su(&b, 6); h->lf_update_mode |= 1 << i; }
    }
    // quantization_params (6.2.9)
    h->base_q_idx = f(&b, 8);
    h->delta_q_y_dc = delta_q(&b); h->delta_q_uv_dc = delta_q(&b); h->delta_q_uv_ac = delta_q(&b);
    // segmentation_params (6.2.11)
    h->seg_update_map = h->seg_temporal_update = h->seg_update_data = 0;
    h->seg_enabled = f(&b, 1);
    if (h->seg_enabled) {
        if ((h->seg_update_map = f(&b, 1))) {
            for (int i = 0; i < 7; i++) h->seg_tree_probs[i] = read_prob(&b);
            h->seg_temporal_update = f(&b, 1);
            for (int i = 0; i < 3; i++) h->seg_pred_probs[i] = h->seg_temporal_update ? read_prob(&b) : 255;
        }
        if ((h->seg_update_data = f(&b, 1))) {
            static const int bits[4] = { 8, 6, 2, 0 }, sgn[4] = { 1, 1, 0, 0 };
            h->seg_abs_or_delta_update = f(&b, 1);
            for (int i = 0; i < VP9_SEGMENTS; i++) {
                h->seg_feature_enabled[i] = 0;
                for (int j = 0; j < VP9_SEG_FEATURES; j++) {
                    int v = 0;
                    if (f(&b, 1)) {
                        h->seg_feature_enabled[i] |= (uint8_t)(1 << j);
                        v = f(&b, bits[j]);
                        if (sgn[j] && f(&b, 1)) v = -v;
                    }
                    h->seg_feature_data[i][j] = (int16_t)v;
                }
            }
        }
    }
    // tile_info (6.2.12)
    const int mi_cols = (h->width + 7) >> 3, sb64_cols = (mi_cols + 7) >> 3;
    int min_log2 = 0; while ((64 << min_log2) < sb64_cols) min_log2++;
    int max_log2 = 1; while ((sb64_cols >> max_log2) >= 4) max_log2++;
    max_log2--;
    h->tile_cols_log2 = min_log2;
    while (h->tile_cols_log2 < max_log2 && f(&b, 1)) h->tile_cols_log2++;
    h->tile_rows_log2 = f(&b, 1);
    if (h->tile_rows_log2) h->tile_rows_log2 += f(&b, 1);
    h->header_size_in_bytes = f(&b, 16);
    h->uncompressed_size = (b.bit + 7) >> 3;   // trailing_bits up to the byte boundary
    if (b.over) return -2;
    if (!h->header_size_in_bytes || h->uncompressed_size + (size_t)h->header_size_in_bytes > len) return -6;
    if (h->frame_type == 0 || h->intra_only) h->started = true;
    return 0;
}

void vp9_refresh(Vp9Hdr *h)
{
    for (int i = 0; i < VP9_REFS; i++)
        if (h->refresh_frame_flags & (1 << i)) { h->ref_width[i] = h->width; h->ref_height[i] = h->height; }
}

int vp9_superframe(const uint8_t *data, size_t len, size_t sizes[8])
{
    if (!len) return 0;
    const uint8_t m = data[len - 1];
    if ((m & 0xe0) == 0xc0) {
        const int frames = (m & 7) + 1, mag = ((m >> 3) & 3) + 1;
        const size_t idx = 2 + (size_t)mag * (size_t)frames;
        if (len >= idx && data[len - idx] == m) {
            const uint8_t *p = data + len - idx + 1;
            size_t total = 0;
            for (int i = 0; i < frames; i++) {
                size_t s = 0;
                for (int k = 0; k < mag; k++) s |= (size_t)p[k] << (8 * k);
                p += mag; sizes[i] = s; total += s;
            }
            if (total > len - idx) return 0;
            return frames;
        }
    }
    sizes[0] = len;
    return 1;
}
