// xehevcdec.c: see xehevcdec.h. Section numbers refer to ITU-T H.265.
#include "xehevcdec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void (*xehevcdec_log)(const char *msg);
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xehevcdec_log) xehevcdec_log(e_); else fprintf(stderr, "xehevcdec: %s\n", e_); } while (0)

// ---- parameter sets as Vulkan's std structures; the session parameters object is made again when one changes ----
static StdVideoH265LevelIdc level(int idc)
{
    static const int lv[] = { 30, 60, 63, 90, 93, 120, 123, 150, 153, 156, 180, 183, 186 };
    for (int i = 0; i < 13; i++) if (idc <= lv[i]) return (StdVideoH265LevelIdc)i;
    return STD_VIDEO_H265_LEVEL_IDC_6_2;
}
static void std_scaling(StdVideoH265ScalingLists *o, const HevcScaling *s)
{
    memset(o, 0, sizeof *o);
    for (int m = 0; m < 6; m++) {
        memcpy(o->ScalingList4x4[m], s->list[0][m], 16);
        memcpy(o->ScalingList8x8[m], s->list[1][m], 64);
        memcpy(o->ScalingList16x16[m], s->list[2][m], 64);
        o->ScalingListDCCoef16x16[m] = s->dc[0][m];
    }
    for (int m = 0; m < 2; m++) { memcpy(o->ScalingList32x32[m], s->list[3][3 * m], 64); o->ScalingListDCCoef32x32[m] = s->dc[1][3 * m]; }
}
// a reference picture set written out explicitly (no inter-RPS prediction): the same sets, as 7.4.8 derives them
static void std_rps(StdVideoH265ShortTermRefPicSet *o, const HevcStRps *r)
{
    memset(o, 0, sizeof *o);
    const int nn = r->num_negative > 16 ? 16 : r->num_negative, np = r->num_positive > 16 ? 16 : r->num_positive;
    o->num_negative_pics = (uint8_t)nn; o->num_positive_pics = (uint8_t)np;
    for (int i = 0, prev = 0; i < nn; i++) {
        o->delta_poc_s0_minus1[i] = (uint16_t)(prev - r->delta_poc[i] - 1); prev = r->delta_poc[i];
        if (r->used[i]) o->used_by_curr_pic_s0_flag |= (uint16_t)(1u << i);
    }
    for (int i = 0, prev = 0; i < np; i++) {
        const int k = r->num_negative + i;
        o->delta_poc_s1_minus1[i] = (uint16_t)(r->delta_poc[k] - prev - 1); prev = r->delta_poc[k];
        if (r->used[k]) o->used_by_curr_pic_s1_flag |= (uint16_t)(1u << i);
    }
}

typedef struct {
    StdVideoH265SequenceParameterSet sps[16]; StdVideoH265PictureParameterSet pps[64]; StdVideoH265VideoParameterSet vps[16];
    StdVideoH265ProfileTierLevel ptl[16]; StdVideoH265DecPicBufMgr dpbm[16]; StdVideoH265ScalingLists ssl[16], psl[64];
    StdVideoH265ShortTermRefPicSet rps[16][65]; StdVideoH265LongTermRefPicsSps lt[16];
} StdSets;

static int update_params(XeHevcDec *d)
{
    XeVkVid *v = &d->vk;
    StdSets *S = calloc(1, sizeof *S);
    if (!S) return -1;
    uint32_t ns = 0, np = 0, nv = 0; bool vps_done[16] = { false };
    for (int id = 0; id < 16; id++) {
        const HevcSps *s = &d->params.sps[id];
        if (!s->valid) continue;
        StdVideoH265SequenceParameterSet *o = &S->sps[ns];
        const int hl = s->max_sub_layers_minus1;
        StdVideoH265ProfileTierLevel *ptl = &S->ptl[ns]; StdVideoH265DecPicBufMgr *dm = &S->dpbm[ns];
        ptl->general_profile_idc = (StdVideoH265ProfileIdc)s->general_profile_idc; ptl->general_level_idc = level(s->general_level_idc);
        ptl->flags.general_progressive_source_flag = 1; ptl->flags.general_frame_only_constraint_flag = 1;
        for (int i = 0; i <= hl && i < 7; i++) {
            dm->max_dec_pic_buffering_minus1[i] = (uint8_t)(s->max_dec_pic_buffering[i] - 1);
            dm->max_num_reorder_pics[i] = (uint8_t)s->max_num_reorder[i]; dm->max_latency_increase_plus1[i] = (uint32_t)s->max_latency_increase_plus1[i];
        }
        o->flags.separate_colour_plane_flag = (uint32_t)s->separate_colour_plane_flag;
        o->flags.conformance_window_flag = s->conf_win_left || s->conf_win_right || s->conf_win_top || s->conf_win_bottom;
        o->flags.sps_sub_layer_ordering_info_present_flag = 1;
        o->flags.scaling_list_enabled_flag = (uint32_t)s->scaling_list_enabled;
        o->flags.sps_scaling_list_data_present_flag = (uint32_t)s->scaling_list_enabled;   // the lists in use (defaults filled in)
        o->flags.amp_enabled_flag = (uint32_t)s->amp_enabled;
        o->flags.sample_adaptive_offset_enabled_flag = (uint32_t)s->sao_enabled;
        o->flags.pcm_enabled_flag = (uint32_t)s->pcm_enabled;
        o->flags.pcm_loop_filter_disabled_flag = (uint32_t)s->pcm_loop_filter_disabled;
        o->flags.long_term_ref_pics_present_flag = (uint32_t)s->long_term_ref_pics_present;
        o->flags.sps_temporal_mvp_enabled_flag = (uint32_t)s->temporal_mvp_enabled;
        o->flags.strong_intra_smoothing_enabled_flag = (uint32_t)s->strong_intra_smoothing_enabled;
        o->flags.vui_parameters_present_flag = 0;
        o->flags.transform_skip_rotation_enabled_flag = (uint32_t)s->transform_skip_rotation_enabled;
        o->flags.transform_skip_context_enabled_flag = (uint32_t)s->transform_skip_context_enabled;
        o->flags.implicit_rdpcm_enabled_flag = (uint32_t)s->implicit_rdpcm_enabled;
        o->flags.explicit_rdpcm_enabled_flag = (uint32_t)s->explicit_rdpcm_enabled;
        o->flags.extended_precision_processing_flag = (uint32_t)s->extended_precision_processing;
        o->flags.intra_smoothing_disabled_flag = (uint32_t)s->intra_smoothing_disabled;
        o->flags.high_precision_offsets_enabled_flag = (uint32_t)s->high_precision_offsets_enabled;
        o->flags.persistent_rice_adaptation_enabled_flag = (uint32_t)s->persistent_rice_adaptation_enabled;
        o->flags.cabac_bypass_alignment_enabled_flag = (uint32_t)s->cabac_bypass_alignment_enabled;
        o->flags.sps_range_extension_flag = s->transform_skip_rotation_enabled || s->transform_skip_context_enabled ||
            s->implicit_rdpcm_enabled || s->explicit_rdpcm_enabled || s->extended_precision_processing || s->intra_smoothing_disabled ||
            s->high_precision_offsets_enabled || s->persistent_rice_adaptation_enabled || s->cabac_bypass_alignment_enabled;
        o->flags.sps_extension_present_flag = o->flags.sps_range_extension_flag;
        o->chroma_format_idc = (StdVideoH265ChromaFormatIdc)s->chroma_format_idc;
        o->pic_width_in_luma_samples = (uint32_t)s->width; o->pic_height_in_luma_samples = (uint32_t)s->height;
        o->sps_video_parameter_set_id = (uint8_t)s->vps_id; o->sps_max_sub_layers_minus1 = (uint8_t)hl;
        o->sps_seq_parameter_set_id = (uint8_t)id;
        o->bit_depth_luma_minus8 = (uint8_t)(s->bit_depth_luma - 8); o->bit_depth_chroma_minus8 = (uint8_t)(s->bit_depth_chroma - 8);
        o->log2_max_pic_order_cnt_lsb_minus4 = (uint8_t)(s->log2_max_poc_lsb - 4);
        o->log2_min_luma_coding_block_size_minus3 = (uint8_t)(s->log2_min_cb - 3);
        o->log2_diff_max_min_luma_coding_block_size = (uint8_t)(s->log2_max_cb - s->log2_min_cb);
        o->log2_min_luma_transform_block_size_minus2 = (uint8_t)(s->log2_min_tb - 2);
        o->log2_diff_max_min_luma_transform_block_size = (uint8_t)(s->log2_max_tb - s->log2_min_tb);
        o->max_transform_hierarchy_depth_inter = (uint8_t)s->max_th_depth_inter; o->max_transform_hierarchy_depth_intra = (uint8_t)s->max_th_depth_intra;
        o->num_short_term_ref_pic_sets = (uint8_t)s->num_short_term_ref_pic_sets;
        o->num_long_term_ref_pics_sps = (uint8_t)s->num_long_term_ref_pics_sps;
        if (s->pcm_enabled) {
            o->pcm_sample_bit_depth_luma_minus1 = (uint8_t)(s->pcm_bit_depth_luma - 1); o->pcm_sample_bit_depth_chroma_minus1 = (uint8_t)(s->pcm_bit_depth_chroma - 1);
            o->log2_min_pcm_luma_coding_block_size_minus3 = (uint8_t)(s->log2_min_pcm_cb - 3);
            o->log2_diff_max_min_pcm_luma_coding_block_size = (uint8_t)(s->log2_max_pcm_cb - s->log2_min_pcm_cb);
        }
        // the crop in the SPS's units (SubWidthC / SubHeightC: 2 for 4:2:0); the parser keeps luma samples
        o->conf_win_left_offset = (uint32_t)s->conf_win_left / 2; o->conf_win_right_offset = (uint32_t)s->conf_win_right / 2;
        o->conf_win_top_offset = (uint32_t)s->conf_win_top / 2; o->conf_win_bottom_offset = (uint32_t)s->conf_win_bottom / 2;
        o->pProfileTierLevel = ptl; o->pDecPicBufMgr = dm;
        if (s->scaling_list_enabled) { std_scaling(&S->ssl[ns], &s->scaling); o->pScalingLists = &S->ssl[ns]; }
        for (int i = 0; i < s->num_short_term_ref_pic_sets && i < 64; i++) std_rps(&S->rps[ns][i], &s->st_rps[i]);
        o->pShortTermRefPicSet = S->rps[ns];
        for (int i = 0; i < s->num_long_term_ref_pics_sps && i < 32; i++) {
            S->lt[ns].lt_ref_pic_poc_lsb_sps[i] = (uint32_t)s->lt_ref_pic_poc_lsb_sps[i];
            if (s->used_by_curr_pic_lt_sps[i]) S->lt[ns].used_by_curr_pic_lt_sps_flag |= 1u << i;
        }
        o->pLongTermRefPicsSps = &S->lt[ns];
        if (!vps_done[s->vps_id & 15]) {   // a VPS for each one named (its contents are not used to decode)
            vps_done[s->vps_id & 15] = true;
            StdVideoH265VideoParameterSet *vp = &S->vps[nv++];
            vp->vps_video_parameter_set_id = (uint8_t)s->vps_id; vp->vps_max_sub_layers_minus1 = (uint8_t)hl;
            vp->flags.vps_temporal_id_nesting_flag = 1;
            vp->pDecPicBufMgr = dm; vp->pProfileTierLevel = ptl;
        }
        ns++;
    }
    for (int id = 0; id < 64; id++) {
        const HevcPps *p = &d->params.pps[id];
        if (!p->valid || !d->params.sps[p->sps_id].valid) continue;
        const HevcSps *s = &d->params.sps[p->sps_id];
        StdVideoH265PictureParameterSet *o = &S->pps[np];
        o->flags.dependent_slice_segments_enabled_flag = (uint32_t)p->dependent_slice_segments_enabled;
        o->flags.output_flag_present_flag = (uint32_t)p->output_flag_present;
        o->flags.sign_data_hiding_enabled_flag = (uint32_t)p->sign_data_hiding_enabled;
        o->flags.cabac_init_present_flag = (uint32_t)p->cabac_init_present;
        o->flags.constrained_intra_pred_flag = (uint32_t)p->constrained_intra_pred;
        o->flags.transform_skip_enabled_flag = (uint32_t)p->transform_skip_enabled;
        o->flags.cu_qp_delta_enabled_flag = (uint32_t)p->cu_qp_delta_enabled;
        o->flags.pps_slice_chroma_qp_offsets_present_flag = (uint32_t)p->slice_chroma_qp_offsets_present;
        o->flags.weighted_pred_flag = (uint32_t)p->weighted_pred; o->flags.weighted_bipred_flag = (uint32_t)p->weighted_bipred;
        o->flags.transquant_bypass_enabled_flag = (uint32_t)p->transquant_bypass_enabled;
        o->flags.tiles_enabled_flag = (uint32_t)p->tiles_enabled;
        o->flags.entropy_coding_sync_enabled_flag = (uint32_t)p->entropy_coding_sync_enabled;
        o->flags.uniform_spacing_flag = (uint32_t)p->uniform_spacing;
        o->flags.loop_filter_across_tiles_enabled_flag = (uint32_t)p->loop_filter_across_tiles;
        o->flags.pps_loop_filter_across_slices_enabled_flag = (uint32_t)p->loop_filter_across_slices;
        o->flags.deblocking_filter_control_present_flag = (uint32_t)p->deblocking_filter_control_present;
        o->flags.deblocking_filter_override_enabled_flag = (uint32_t)p->deblocking_filter_override_enabled;
        o->flags.pps_deblocking_filter_disabled_flag = (uint32_t)p->pps_deblocking_filter_disabled;
        o->flags.pps_scaling_list_data_present_flag = (uint32_t)p->scaling_list_data_present;
        o->flags.lists_modification_present_flag = (uint32_t)p->lists_modification_present;
        o->flags.slice_segment_header_extension_present_flag = (uint32_t)p->slice_segment_header_extension_present;
        o->flags.cross_component_prediction_enabled_flag = (uint32_t)p->cross_component_prediction_enabled;
        o->flags.chroma_qp_offset_list_enabled_flag = (uint32_t)p->chroma_qp_offset_list_enabled;
        o->flags.pps_range_extension_flag = p->log2_max_transform_skip_size > 2 || p->cross_component_prediction_enabled ||
            p->chroma_qp_offset_list_enabled || p->log2_sao_offset_scale_luma || p->log2_sao_offset_scale_chroma;
        o->flags.pps_extension_present_flag = o->flags.pps_range_extension_flag;
        o->pps_pic_parameter_set_id = (uint8_t)id; o->pps_seq_parameter_set_id = (uint8_t)p->sps_id;
        o->sps_video_parameter_set_id = (uint8_t)s->vps_id;
        o->num_extra_slice_header_bits = (uint8_t)p->num_extra_slice_header_bits;
        o->num_ref_idx_l0_default_active_minus1 = (uint8_t)(p->num_ref_idx_l0_default_active - 1);
        o->num_ref_idx_l1_default_active_minus1 = (uint8_t)(p->num_ref_idx_l1_default_active - 1);
        o->init_qp_minus26 = (int8_t)p->init_qp_minus26; o->diff_cu_qp_delta_depth = (uint8_t)p->diff_cu_qp_delta_depth;
        o->pps_cb_qp_offset = (int8_t)p->cb_qp_offset; o->pps_cr_qp_offset = (int8_t)p->cr_qp_offset;
        o->pps_beta_offset_div2 = (int8_t)p->beta_offset_div2; o->pps_tc_offset_div2 = (int8_t)p->tc_offset_div2;
        o->log2_parallel_merge_level_minus2 = (uint8_t)(p->log2_parallel_merge_level - 2);
        o->log2_max_transform_skip_block_size_minus2 = (uint8_t)(p->log2_max_transform_skip_size > 2 ? p->log2_max_transform_skip_size - 2 : 0);
        o->diff_cu_chroma_qp_offset_depth = (uint8_t)p->diff_cu_chroma_qp_offset_depth;
        o->chroma_qp_offset_list_len_minus1 = (uint8_t)(p->chroma_qp_offset_list_len ? p->chroma_qp_offset_list_len - 1 : 0);
        for (int i = 0; i < 6; i++) { o->cb_qp_offset_list[i] = (int8_t)p->cb_qp_offset_list[i]; o->cr_qp_offset_list[i] = (int8_t)p->cr_qp_offset_list[i]; }
        o->log2_sao_offset_scale_luma = (uint8_t)p->log2_sao_offset_scale_luma; o->log2_sao_offset_scale_chroma = (uint8_t)p->log2_sao_offset_scale_chroma;
        o->num_tile_columns_minus1 = (uint8_t)(p->num_tile_columns - 1); o->num_tile_rows_minus1 = (uint8_t)(p->num_tile_rows - 1);
        int cols[21], rows[23]; hevc_tiles(s, p, cols, rows);
        for (int i = 0; i < p->num_tile_columns - 1 && i < 19; i++) o->column_width_minus1[i] = (uint16_t)(cols[i] - 1);
        for (int i = 0; i < p->num_tile_rows - 1 && i < 21; i++) o->row_height_minus1[i] = (uint16_t)(rows[i] - 1);
        if (p->scaling_list_data_present) { std_scaling(&S->psl[np], &p->scaling); o->pScalingLists = &S->psl[np]; }
        np++;
    }
    VkVideoDecodeH265SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_SESSION_PARAMETERS_ADD_INFO_KHR, NULL,
        nv, S->vps, ns, S->sps, np, S->pps };
    VkVideoDecodeH265SessionParametersCreateInfoKHR h = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 16, 16, 64, &add };
    VkVideoSessionParametersCreateInfoKHR ci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &h, 0, VK_NULL_HANDLE, v->session };
    if (v->params) { v->vkDestroyVideoSessionParametersKHR(v->dev, v->params, NULL); v->params = VK_NULL_HANDLE; }
    const VkResult r = v->vkCreateVideoSessionParametersKHR(v->dev, &ci, NULL, &v->params);
    free(S);
    if (r != VK_SUCCESS) { XERR("vkCreateVideoSessionParametersKHR = %d", r); return -1; }
    d->params_dirty = false;
    return 0;
}

// ---- reference picture set (8.3.2), as hevcdec.c: surfaces of the current lists, the rest kept or dropped ----
typedef struct { int st_before[16], st_after[16], lt_curr[16], n_before, n_after, n_lt; } Rps;
static int find_poc(const XeHevcDec *d, int poc, bool lsb_only, int max_lsb)
{
    for (int i = 0; i < XEHEVC_SURFACES; i++)
        if (d->ref[i] && (lsb_only ? (d->poc[i] & (max_lsb - 1)) == poc : d->poc[i] == poc)) return i;
    return -1;
}
static int apply_rps(XeHevcDec *d, const HevcSps *sps, const HevcSlice *s, int poc, bool irap_nro, Rps *o)
{
    memset(o, 0, sizeof *o);
    if (hevc_is_irap(s->nal_type) && irap_nro) for (int i = 0; i < XEHEVC_SURFACES; i++) d->ref[i] = 0;
    if (hevc_is_idr(s->nal_type)) return 0;
    const int max_lsb = 1 << sps->log2_max_poc_lsb;
    bool keep[XEHEVC_SURFACES] = { false }, lt[XEHEVC_SURFACES] = { false };
    int missing = 0, msb_cycle = 0;
    for (int i = 0; i < s->num_long_term_sps + s->num_long_term_pics; i++) {
        if (i == 0 || i == s->num_long_term_sps) msb_cycle = s->lt_delta_msb_cycle[i]; else msb_cycle += s->lt_delta_msb_cycle[i];
        int p = s->lt_poc_lsb[i]; const bool lsb_only = !s->lt_msb_present[i];
        if (!lsb_only) p += poc - msb_cycle * max_lsb - (poc & (max_lsb - 1));
        const int k = find_poc(d, p, lsb_only, max_lsb);
        if (k < 0) { missing++; continue; }
        keep[k] = lt[k] = true;
        if (s->lt_used[i] && o->n_lt < 8) o->lt_curr[o->n_lt++] = k;
    }
    for (int i = 0; i < s->st_rps.num_negative + s->st_rps.num_positive; i++) {
        const int k = find_poc(d, poc + s->st_rps.delta_poc[i], false, max_lsb);
        if (k < 0 || lt[k]) { if (s->st_rps.used[i]) missing++; continue; }
        keep[k] = true;
        if (!s->st_rps.used[i]) continue;
        if (i < s->st_rps.num_negative) { if (o->n_before < 8) o->st_before[o->n_before++] = k; }
        else if (o->n_after < 8) o->st_after[o->n_after++] = k;
    }
    for (int i = 0; i < XEHEVC_SURFACES; i++) d->ref[i] = keep[i] ? (lt[i] ? 2 : 1) : 0;
    return missing;
}

static void push_out(XeHevcDec *d, int surf, int poc, int w, int h, int x0, int y0)
{
    if (d->nout < 4) { d->out[d->nout++] = (XeHevcOut){ surf, poc, w, h, x0, y0 }; d->busy[surf] = true; }
}
bool xehevcdec_pop(XeHevcDec *d)
{
    if (!d->nout) return false;
    const XeHevcOut o = d->out[0];
    memmove(d->out, d->out + 1, sizeof d->out[0] * (size_t)--d->nout);
    d->cur_surf = o.surf; d->cur_poc = o.poc; d->cur_w = o.w; d->cur_h = o.h; d->cur_x0 = o.x0; d->cur_y0 = o.y0;
    return true;
}
void xehevcdec_release(XeHevcDec *d, int surf)
{
    if (surf < 0 || surf >= XEHEVC_SURFACES) return;
    for (int i = 0; i < d->nout; i++) if (d->out[i].surf == surf) return;
    d->busy[surf] = false;
}

// ---- one picture: the access unit gathered so far ----
static int decode_pending(XeHevcDec *d)
{
    if (!d->auSlices) return 0;
    XeVkVid *v = &d->vk;
    const int nAu = d->auSlices; d->auSlices = 0;
    const HevcSlice *sl = &d->auFirst;
    const HevcPps *pps = &d->params.pps[sl->pps_id]; const HevcSps *sps = &d->params.sps[pps->sps_id];
    if ((unsigned)sps->width > v->maxExt.width || (unsigned)sps->height > v->maxExt.height) {
        XERR("%dx%d is larger than the session (%ux%u)", sps->width, sps->height, v->maxExt.width, v->maxExt.height); d->auN = 0; return -1;
    }
    if (sps->bit_depth_luma != d->bit_depth || sps->bit_depth_chroma != d->bit_depth || sps->chroma_format_idc != 1) {
        XERR("%d-bit chroma format %d picture in a %d-bit 4:2:0 session", sps->bit_depth_luma, sps->chroma_format_idc, d->bit_depth); d->auN = 0; return -1;
    }
    const int t = sl->nal_type;
    const bool irap = hevc_is_irap(t);
    bool nro = false;
    if (irap) { nro = hevc_is_idr(t) || (t >= HEVC_NAL_BLA_W_LP && t <= 18) || d->first_pic || d->after_eos; d->skip_rasl = nro; }
    d->first_pic = false; d->after_eos = false;
    if ((t == 8 || t == 9) && d->skip_rasl) { d->auN = 0; return 0; }   // RASL after the CRA decoding starts at (8.1.3)
    const int poc = hevc_poc(&d->pocst, sps, sl, nro);
    Rps r; const int missing = apply_rps(d, sps, sl, poc, irap && nro, &r);
    if (missing && d->verbose) printf("  xehevcdec: POC %d: %d reference pictures missing\n", poc, missing);
    int surf = -1;
    for (int i = 0; i < XEHEVC_SURFACES && surf < 0; i++) if (!d->busy[i] && !d->ref[i]) surf = i;
    if (surf < 0) { XERR("no free surface (the caller holds too many)"); d->auN = 0; return -1; }
    if (d->params_dirty && update_params(d)) { d->auN = 0; return -1; }
    if (xevk_bitstream(v, d->au, d->auN)) { d->auN = 0; return -1; }
    d->auN = 0;

    // the references of the current lists, each in the DPB slot of its surface (HEVC's HCP takes 8 at most)
    const VkExtent2D ext = { (uint32_t)sps->width, (uint32_t)sps->height };
    VkVideoPictureResourceInfoKHR res[XEHEVC_SURFACES];
    for (int i = 0; i < XEHEVC_SURFACES; i++) res[i] = xevk_res(v, i, ext);
    StdVideoDecodeH265ReferenceInfo rinfo[XEHEVC_SURFACES]; VkVideoDecodeH265DpbSlotInfoKHR rslot[XEHEVC_SURFACES];
    VkVideoReferenceSlotInfoKHR refs[XEHEVC_SURFACES]; int nref = 0;
    StdVideoDecodeH265PictureInfo pi = { 0 };
    memset(pi.RefPicSetStCurrBefore, 0xff, sizeof pi.RefPicSetStCurrBefore);
    memset(pi.RefPicSetStCurrAfter, 0xff, sizeof pi.RefPicSetStCurrAfter);
    memset(pi.RefPicSetLtCurr, 0xff, sizeof pi.RefPicSetLtCurr);
    const int *lists[3] = { r.st_before, r.st_after, r.lt_curr }; const int counts[3] = { r.n_before, r.n_after, r.n_lt };
    uint8_t *dst[3] = { pi.RefPicSetStCurrBefore, pi.RefPicSetStCurrAfter, pi.RefPicSetLtCurr };
    for (int l = 0; l < 3; l++) for (int i = 0; i < counts[l]; i++) {
        const int k = lists[l][i];
        dst[l][i] = (uint8_t)k;
        bool dup = false; for (int j = 0; j < nref; j++) if (refs[j].slotIndex == k) dup = true;
        if (dup) continue;
        memset(&rinfo[nref], 0, sizeof rinfo[nref]);
        rinfo[nref].flags.used_for_long_term_reference = d->ref[k] == 2;
        rinfo[nref].PicOrderCntVal = d->poc[k];
        rslot[nref] = (VkVideoDecodeH265DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_DPB_SLOT_INFO_KHR, NULL, &rinfo[nref] };
        refs[nref] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &rslot[nref], k, &res[k] };
        nref++;
    }
    StdVideoDecodeH265ReferenceInfo cinfo = { 0 }; cinfo.PicOrderCntVal = poc;
    VkVideoDecodeH265DpbSlotInfoKHR cslot = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_DPB_SLOT_INFO_KHR, NULL, &cinfo };
    VkVideoReferenceSlotInfoKHR setup = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &cslot, surf, &res[surf] };
    pi.flags.IrapPicFlag = irap; pi.flags.IdrPicFlag = hevc_is_idr(t);
    pi.flags.IsReference = !(t <= 14 && !(t & 1));   // sub-layer non-reference pictures: the even types up to 14
    pi.flags.short_term_ref_pic_set_sps_flag = (uint32_t)sl->short_term_ref_pic_set_sps_flag;
    pi.sps_video_parameter_set_id = (uint8_t)sps->vps_id; pi.pps_seq_parameter_set_id = (uint8_t)pps->sps_id;
    pi.pps_pic_parameter_set_id = (uint8_t)sl->pps_id;
    pi.NumDeltaPocsOfRefRpsIdx = (uint8_t)sl->st_rps_ref_num_delta;
    pi.PicOrderCntVal = poc;
    pi.NumBitsForSTRefPicSetInSlice = (uint16_t)sl->st_rps_bits;
    VkVideoDecodeH265PictureInfoKHR hpi = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_PICTURE_INFO_KHR, NULL, &pi, (uint32_t)nAu, d->auOff };
    VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &hpi, 0, VK_NULL_HANDLE, 0, 0, res[surf], &setup, (uint32_t)nref, refs };
    if (xevk_decode(v, &di, &d->engine_ms)) return -1;
    if (d->verbose)
        printf("  dec: surf %2d nal %2d %c POC %4d slices %d refs %d (%d/%d/%d) rpsbits %d, %.2f ms\n", surf, t, "BPI"[sl->slice_type % 3],
               poc, nAu, nref, r.n_before, r.n_after, r.n_lt, sl->st_rps_bits, d->engine_ms);
    d->poc[surf] = poc; d->ref[surf] = 1;   // the current picture is a short-term reference (8.3.2)
    if (!sl->pic_output_flag) return 0;
    push_out(d, surf, poc, sps->width - sps->conf_win_left - sps->conf_win_right, sps->height - sps->conf_win_top - sps->conf_win_bottom,
             sps->conf_win_left, sps->conf_win_top);
    return 1;
}

int xehevcdec_flush(XeHevcDec *d) { return decode_pending(d); }

int xehevcdec_nal(XeHevcDec *d, const uint8_t *nal, size_t len)
{
    if (len < 2) return 0;
    const int t = (nal[0] >> 1) & 63, layer = (nal[0] & 1) << 5 | nal[1] >> 3;
    if (layer) return 0;                                       // base layer only
    if (t <= HEVC_NAL_RSV_IRAP_23) {
        if (t > HEVC_NAL_CRA || (t >= 10 && t <= 15)) return 0;   // reserved types
        HevcSlice s;
        if (hevc_parse_slice_header(&d->params, nal, len, &s)) { XERR("slice header parse failed"); return -1; }
        int r = 0;
        if (d->auSlices && s.first_slice_segment_in_pic) r = decode_pending(d);
        if (r < 0) return r;
        if (!d->auSlices) {
            if (!s.first_slice_segment_in_pic) return r;      // the start of the picture was lost
            d->auFirst = s;
        }
        if (d->auSlices >= (int)(sizeof d->auOff / sizeof d->auOff[0]) || d->auN + len + 3 > d->auCap) { XERR("access unit too large"); return -1; }
        d->auOff[d->auSlices++] = (uint32_t)d->auN;
        d->au[d->auN++] = 0; d->au[d->auN++] = 0; d->au[d->auN++] = 1; memcpy(d->au + d->auN, nal, len); d->auN += len;
        return r;
    }
    int r = 0;
    if ((t >= HEVC_NAL_VPS && t <= HEVC_NAL_EOB) || t == HEVC_NAL_SEI_PREFIX || (t >= 41 && t <= 44) || (t >= 48 && t <= 55)) r = decode_pending(d);
    if (t == HEVC_NAL_SPS) { if (hevc_parse_sps(&d->params, nal, len) >= 0) d->params_dirty = true; }
    else if (t == HEVC_NAL_PPS) { if (hevc_parse_pps(&d->params, nal, len) >= 0) d->params_dirty = true; }
    else if (t == HEVC_NAL_EOS || t == HEVC_NAL_EOB) { d->after_eos = true; d->pocst.prev_poc_tid0 = 0; }
    return r;
}

int xehevcdec_read(XeHevcDec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h)
{
    const unsigned x0 = surf == d->cur_surf ? (unsigned)d->cur_x0 : 0, y0 = surf == d->cur_surf ? (unsigned)d->cur_y0 : 0;
    return xevk_read(&d->vk, surf, x0, y0, y, ystride, uv, uvstride, w, h);
}

int xehevcdec_open(XeHevcDec *d, int bit_depth, unsigned maxW, unsigned maxH)
{
    memset(d, 0, sizeof *d);
    if (bit_depth != 8 && bit_depth != 10) { XERR("%d-bit is not supported (8 and 10 are)", bit_depth); return -1; }
    d->bit_depth = bit_depth; d->first_pic = true; d->after_eos = true; d->cur_surf = -1;
    xevk_log = xehevcdec_log;
    VkVideoDecodeH265ProfileInfoKHR prof = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_PROFILE_INFO_KHR, NULL,
        bit_depth == 10 ? STD_VIDEO_H265_PROFILE_IDC_MAIN_10 : STD_VIDEO_H265_PROFILE_IDC_MAIN };
    VkVideoDecodeH265CapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_CAPABILITIES_KHR };
    const XeVkCfg c = { "xehevcdec", VK_VIDEO_CODEC_OPERATION_DECODE_H265_BIT_KHR, &prof, &caps, "VK_KHR_video_decode_h265", NULL,
        bit_depth, maxW, maxH, XEHEVC_SURFACES, 8 };
    // the profile structure is read again at every image and buffer creation: keep it alive through xevk_open
    if (xevk_open(&d->vk, &c)) { xehevcdec_close(d); return -1; }
    d->vk.prof.pNext = NULL;   // not used after the session exists
    d->opened = true;
    d->auCap = (size_t)maxW * maxH * 2 > (4u << 20) ? (size_t)maxW * maxH * 2 : (4u << 20);
    if (!(d->au = malloc(d->auCap))) { xehevcdec_close(d); return -1; }
    return 0;
}

void xehevcdec_close(XeHevcDec *d)
{
    if (d->vk.dev || d->vk.inst) xevk_close(&d->vk);
    free(d->au);
    memset(d, 0, sizeof *d);
}
