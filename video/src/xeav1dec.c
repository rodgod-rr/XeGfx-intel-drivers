// xeav1dec.c: see xeav1dec.h. Section numbers refer to the AV1 Bitstream & Decoding Process Specification.
#include "xeav1dec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void (*xeav1dec_log)(const char *msg);
#define XERR(...) do { char e_[256]; snprintf(e_, sizeof e_, __VA_ARGS__); if (xeav1dec_log) xeav1dec_log(e_); else fprintf(stderr, "xeav1dec: %s\n", e_); } while (0)

// ---- the sequence header as the session parameters (one per parameters object) ----
static int update_params(XeAv1Dec *d)
{
    XeVkVid *v = &d->vk; const Av1Seq *s = &d->st.seq;
    StdVideoAV1ColorConfig cc = { 0 };
    cc.flags.mono_chrome = (uint32_t)s->mono_chrome; cc.flags.color_range = (uint32_t)s->color_range;
    cc.flags.separate_uv_delta_q = (uint32_t)s->separate_uv_delta_q; cc.flags.color_description_present_flag = (uint32_t)s->color_description_present;
    cc.BitDepth = (uint8_t)s->bit_depth; cc.subsampling_x = (uint8_t)s->subsampling_x; cc.subsampling_y = (uint8_t)s->subsampling_y;
    cc.color_primaries = (StdVideoAV1ColorPrimaries)s->color_primaries;
    cc.transfer_characteristics = (StdVideoAV1TransferCharacteristics)s->transfer_characteristics;
    cc.matrix_coefficients = (StdVideoAV1MatrixCoefficients)s->matrix_coefficients;
    cc.chroma_sample_position = (StdVideoAV1ChromaSamplePosition)s->chroma_sample_position;
    StdVideoAV1SequenceHeader sh = { 0 };
    sh.flags.still_picture = (uint32_t)s->still_picture; sh.flags.reduced_still_picture_header = (uint32_t)s->reduced_still_picture_header;
    sh.flags.use_128x128_superblock = (uint32_t)s->use_128x128_superblock; sh.flags.enable_filter_intra = (uint32_t)s->enable_filter_intra;
    sh.flags.enable_intra_edge_filter = (uint32_t)s->enable_intra_edge_filter;
    sh.flags.enable_interintra_compound = (uint32_t)s->enable_interintra_compound;
    sh.flags.enable_masked_compound = (uint32_t)s->enable_masked_compound; sh.flags.enable_warped_motion = (uint32_t)s->enable_warped_motion;
    sh.flags.enable_dual_filter = (uint32_t)s->enable_dual_filter; sh.flags.enable_order_hint = (uint32_t)s->enable_order_hint;
    sh.flags.enable_jnt_comp = (uint32_t)s->enable_jnt_comp; sh.flags.enable_ref_frame_mvs = (uint32_t)s->enable_ref_frame_mvs;
    sh.flags.frame_id_numbers_present_flag = (uint32_t)s->frame_id_numbers_present; sh.flags.enable_superres = (uint32_t)s->enable_superres;
    sh.flags.enable_cdef = (uint32_t)s->enable_cdef; sh.flags.enable_restoration = (uint32_t)s->enable_restoration;
    sh.flags.film_grain_params_present = (uint32_t)s->film_grain_params_present;
    sh.seq_profile = (StdVideoAV1Profile)s->profile;
    sh.frame_width_bits_minus_1 = (uint8_t)s->frame_width_bits_minus_1; sh.frame_height_bits_minus_1 = (uint8_t)s->frame_height_bits_minus_1;
    sh.max_frame_width_minus_1 = (uint16_t)s->max_frame_width_minus_1; sh.max_frame_height_minus_1 = (uint16_t)s->max_frame_height_minus_1;
    sh.delta_frame_id_length_minus_2 = (uint8_t)s->delta_frame_id_length_minus_2;
    sh.additional_frame_id_length_minus_1 = (uint8_t)s->additional_frame_id_length_minus_1;
    sh.order_hint_bits_minus_1 = (uint8_t)(s->order_hint_bits ? s->order_hint_bits - 1 : 0);
    sh.seq_force_integer_mv = (uint8_t)s->seq_force_integer_mv; sh.seq_force_screen_content_tools = (uint8_t)s->seq_force_screen_content_tools;
    sh.pColorConfig = &cc;
    VkVideoDecodeAV1SessionParametersCreateInfoKHR a = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, &sh };
    VkVideoSessionParametersCreateInfoKHR ci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &a, 0, VK_NULL_HANDLE, v->session };
    if (v->params) { v->vkDestroyVideoSessionParametersKHR(v->dev, v->params, NULL); v->params = VK_NULL_HANDLE; }
    const VkResult r = v->vkCreateVideoSessionParametersKHR(v->dev, &ci, NULL, &v->params);
    if (r != VK_SUCCESS) { XERR("vkCreateVideoSessionParametersKHR = %d", r); return -1; }
    d->seq_dirty = false;
    return 0;
}

static void push_out(XeAv1Dec *d, int surf, int w, int h)
{
    if (d->nout < 4) { d->out[d->nout++] = (XeAv1Out){ surf, w, h }; d->busy[surf] = true; }
}
bool xeav1dec_pop(XeAv1Dec *d)
{
    if (!d->nout) return false;
    const XeAv1Out o = d->out[0];
    memmove(d->out, d->out + 1, sizeof d->out[0] * (size_t)--d->nout);
    d->cur_surf = o.surf; d->cur_w = o.w; d->cur_h = o.h;
    return true;
}
void xeav1dec_release(XeAv1Dec *d, int surf)
{
    if (surf < 0 || surf >= XEAV1_SURFACES) return;
    for (int i = 0; i < d->nout; i++) if (d->out[i].surf == surf) return;
    d->busy[surf] = false;
}

static int tu(XeAv1Dec *d, const uint8_t *buf, size_t n);
static void ref_info(const XeAv1Dec *d, int surf, StdVideoDecodeAV1ReferenceInfo *ri)
{
    const XeAv1Surf *m = &d->sf[surf];
    memset(ri, 0, sizeof *ri);
    ri->flags.disable_frame_end_update_cdf = (uint32_t)m->disable_frame_end_update_cdf;
    ri->flags.segmentation_enabled = (uint32_t)m->seg_enabled;
    ri->frame_type = (uint8_t)m->frame_type; ri->RefFrameSignBias = (uint8_t)m->sign_bias; ri->OrderHint = (uint8_t)m->order_hint;
    for (int i = 0; i < 8; i++) ri->SavedOrderHints[i] = (uint8_t)m->saved_order_hints[i];
}

// ---- one frame: the header in d->f and its tiles in d->bs ----
static int decode_frame(XeAv1Dec *d)
{
    XeVkVid *v = &d->vk; Av1Frame *f = &d->f; const Av1Seq *s = &d->st.seq;
    // an inter frame whose references were never decoded (the stream was joined after its key frame): left out with the
    // slots it refreshes until a key or intra-only frame refills them, as dav1d does
    if (!f->frame_is_intra) {
        bool miss = false;
        for (int i = 0; i < 7; i++) if (d->ref[f->ref_frame_idx[i]] < 0) miss = true;
        if (miss) {
            for (int i = 0; i < 8; i++) if (f->refresh_frame_flags & (1 << i)) d->ref[i] = -1;
            av1_end_frame(&d->st, f);
            d->nskipped++;
            return 0;
        }
    }
    if ((unsigned)f->upscaled_width > v->maxExt.width || (unsigned)f->frame_height > v->maxExt.height) {
        XERR("%dx%d is larger than the session (%ux%u)", f->upscaled_width, f->frame_height, v->maxExt.width, v->maxExt.height); return -1;
    }
    if (s->mono_chrome || !s->subsampling_x || !s->subsampling_y || s->bit_depth != d->bit_depth) {
        XERR("%d-bit %s frame in a %d-bit 4:2:0 session", s->bit_depth, s->mono_chrome ? "monochrome" : "non-4:2:0", d->bit_depth); return -1;
    }
    if (d->seq_dirty && update_params(d)) return -1;
    int surf = -1;
    for (int i = 0; i < XEAV1_SURFACES && surf < 0; i++) {
        bool used = d->busy[i];
        for (int k = 0; k < 8; k++) if (d->ref[k] == i) used = true;
        if (!used) surf = i;
    }
    if (surf < 0) { XERR("no free surface (the caller holds too many)"); return -1; }
    if (s->film_grain_params_present && f->fg.apply_grain && !d->ngrain++) XERR("film grain not applied (no synthesis before Xe2)");
    if (xevk_bitstream(v, d->bs, d->bsN)) return -1;

    // tiles: superblock sizes from the MiColStarts / MiRowStarts the parser derived (5.9.15)
    const int sbShift = s->use_128x128_superblock ? 5 : 4;
    uint16_t miCol[65], miRow[65], wsb[64], hsb[64];
    for (int i = 0; i <= f->tile_cols && i < 65; i++) miCol[i] = (uint16_t)f->mi_col_starts[i];
    for (int i = 0; i <= f->tile_rows && i < 65; i++) miRow[i] = (uint16_t)f->mi_row_starts[i];
    for (int i = 0; i < f->tile_cols && i < 64; i++) wsb[i] = (uint16_t)(((f->mi_col_starts[i + 1] - f->mi_col_starts[i] + (1 << sbShift) - 1) >> sbShift) - 1);
    for (int i = 0; i < f->tile_rows && i < 64; i++) hsb[i] = (uint16_t)(((f->mi_row_starts[i + 1] - f->mi_row_starts[i] + (1 << sbShift) - 1) >> sbShift) - 1);
    StdVideoAV1TileInfo ti = { 0 };
    ti.flags.uniform_tile_spacing_flag = (uint32_t)f->uniform_tile_spacing;
    ti.TileCols = (uint8_t)f->tile_cols; ti.TileRows = (uint8_t)f->tile_rows;
    ti.context_update_tile_id = (uint16_t)f->context_update_tile_id;
    ti.tile_size_bytes_minus_1 = (uint8_t)(f->tile_size_bytes - 1);
    ti.pMiColStarts = miCol; ti.pMiRowStarts = miRow; ti.pWidthInSbsMinus1 = wsb; ti.pHeightInSbsMinus1 = hsb;
    StdVideoAV1Quantization q = { 0 };
    q.flags.using_qmatrix = (uint32_t)f->using_qmatrix; q.flags.diff_uv_delta = (uint32_t)f->diff_uv_delta;
    q.base_q_idx = (uint8_t)f->base_q_idx; q.DeltaQYDc = (int8_t)f->delta_q_y_dc;
    q.DeltaQUDc = (int8_t)f->delta_q_u_dc; q.DeltaQUAc = (int8_t)f->delta_q_u_ac;
    q.DeltaQVDc = (int8_t)f->delta_q_v_dc; q.DeltaQVAc = (int8_t)f->delta_q_v_ac;
    q.qm_y = (uint8_t)f->qm_y; q.qm_u = (uint8_t)f->qm_u; q.qm_v = (uint8_t)f->qm_v;
    StdVideoAV1Segmentation seg = { 0 };
    for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) {
        if (f->seg_feature_enabled[i][j]) seg.FeatureEnabled[i] |= (uint8_t)(1u << j);
        seg.FeatureData[i][j] = (int16_t)f->seg_feature_data[i][j];
    }
    StdVideoAV1LoopFilter lf = { 0 };
    lf.flags.loop_filter_delta_enabled = (uint32_t)f->lf_delta_enabled; lf.flags.loop_filter_delta_update = (uint32_t)f->lf_delta_update;
    for (int i = 0; i < 4; i++) lf.loop_filter_level[i] = (uint8_t)f->lf_level[i];
    lf.loop_filter_sharpness = (uint8_t)f->lf_sharpness;
    for (int i = 0; i < 8; i++) lf.loop_filter_ref_deltas[i] = (int8_t)f->lf_ref_deltas[i];
    for (int i = 0; i < 2; i++) lf.loop_filter_mode_deltas[i] = (int8_t)f->lf_mode_deltas[i];
    // CDEF: the coded secondary strengths (the parser keeps the derived 4 for a coded 3)
    StdVideoAV1CDEF cdef = { 0 };
    cdef.cdef_damping_minus_3 = (uint8_t)(f->cdef_damping >= 3 ? f->cdef_damping - 3 : 0); cdef.cdef_bits = (uint8_t)f->cdef_bits;
    for (int i = 0; i < 8; i++) {
        cdef.cdef_y_pri_strength[i] = (uint8_t)f->cdef_y_pri[i]; cdef.cdef_y_sec_strength[i] = (uint8_t)(f->cdef_y_sec[i] == 4 ? 3 : f->cdef_y_sec[i]);
        cdef.cdef_uv_pri_strength[i] = (uint8_t)f->cdef_uv_pri[i]; cdef.cdef_uv_sec_strength[i] = (uint8_t)(f->cdef_uv_sec[i] == 4 ? 3 : f->cdef_uv_sec[i]);
    }
    // loop restoration: the type per plane, the unit size as log2(size) - 5
    StdVideoAV1LoopRestoration lr = { 0 };
    for (int p = 0; p < 3; p++) {
        lr.FrameRestorationType[p] = (StdVideoAV1FrameRestorationType)f->lr_type[p];
        const int sz = f->lr_size[p];
        lr.LoopRestorationSize[p] = (uint16_t)(sz >= 256 ? 3 : sz >= 128 ? 2 : sz >= 64 ? 1 : 0);
    }
    StdVideoAV1GlobalMotion gm = { 0 };
    for (int i = 0; i < 8; i++) { gm.GmType[i] = (uint8_t)f->gm_type[i]; for (int k = 0; k < 6; k++) gm.gm_params[i][k] = f->gm_params[i][k]; }
    StdVideoAV1FilmGrain fg = { 0 };
    StdVideoDecodeAV1PictureInfo pi = { 0 };
    pi.flags.error_resilient_mode = (uint32_t)f->error_resilient_mode; pi.flags.disable_cdf_update = (uint32_t)f->disable_cdf_update;
    pi.flags.use_superres = (uint32_t)f->use_superres;
    pi.flags.render_and_frame_size_different = f->render_width != f->upscaled_width || f->render_height != f->frame_height;
    pi.flags.allow_screen_content_tools = (uint32_t)f->allow_screen_content_tools;
    pi.flags.is_filter_switchable = f->interpolation_filter == AV1_SWITCHABLE;
    pi.flags.force_integer_mv = (uint32_t)f->force_integer_mv; pi.flags.frame_size_override_flag = (uint32_t)f->frame_size_override_flag;
    pi.flags.allow_intrabc = (uint32_t)f->allow_intrabc; pi.flags.frame_refs_short_signaling = (uint32_t)f->frame_refs_short_signaling;
    pi.flags.allow_high_precision_mv = (uint32_t)f->allow_high_precision_mv;
    pi.flags.is_motion_mode_switchable = (uint32_t)f->is_motion_mode_switchable; pi.flags.use_ref_frame_mvs = (uint32_t)f->use_ref_frame_mvs;
    pi.flags.disable_frame_end_update_cdf = (uint32_t)f->disable_frame_end_update_cdf;
    pi.flags.allow_warped_motion = (uint32_t)f->allow_warped_motion; pi.flags.reduced_tx_set = (uint32_t)f->reduced_tx_set;
    pi.flags.reference_select = (uint32_t)f->reference_select; pi.flags.skip_mode_present = (uint32_t)f->skip_mode_present;
    pi.flags.delta_q_present = (uint32_t)f->delta_q_present; pi.flags.delta_lf_present = (uint32_t)f->delta_lf_present;
    pi.flags.delta_lf_multi = (uint32_t)f->delta_lf_multi;
    pi.flags.segmentation_enabled = (uint32_t)f->seg_enabled; pi.flags.segmentation_update_map = (uint32_t)f->seg_update_map;
    pi.flags.segmentation_temporal_update = (uint32_t)f->seg_temporal_update; pi.flags.segmentation_update_data = (uint32_t)f->seg_update_data;
    pi.flags.UsesLr = (uint32_t)f->uses_lr;
    pi.flags.usesChromaLr = f->lr_type[1] != AV1_RESTORE_NONE || f->lr_type[2] != AV1_RESTORE_NONE;
    pi.flags.apply_grain = 0;
    pi.frame_type = (StdVideoAV1FrameType)f->frame_type; pi.current_frame_id = (uint32_t)f->current_frame_id;
    pi.OrderHint = (uint8_t)f->order_hint; pi.primary_ref_frame = (uint8_t)f->primary_ref_frame;
    pi.refresh_frame_flags = (uint8_t)f->refresh_frame_flags;
    pi.interpolation_filter = (StdVideoAV1InterpolationFilter)f->interpolation_filter; pi.TxMode = (StdVideoAV1TxMode)f->tx_mode;
    pi.delta_q_res = (uint8_t)f->delta_q_res; pi.delta_lf_res = (uint8_t)f->delta_lf_res;
    pi.SkipModeFrame[0] = (uint8_t)f->skip_mode_frame[0]; pi.SkipModeFrame[1] = (uint8_t)f->skip_mode_frame[1];
    pi.coded_denom = (uint8_t)(f->use_superres ? f->superres_denom - 9 : 0);
    for (int i = 0; i < 8; i++) pi.OrderHints[i] = (uint8_t)f->order_hints[i];
    pi.pTileInfo = &ti; pi.pQuantization = &q; pi.pSegmentation = &seg; pi.pLoopFilter = &lf; pi.pCDEF = &cdef;
    pi.pLoopRestoration = &lr; pi.pGlobalMotion = &gm; pi.pFilmGrain = &fg;

    // references: LAST..ALTREF by slot; an intra-only frame that loads its CDFs from a reference names only that one
    const VkExtent2D ext = { (uint32_t)f->upscaled_width, (uint32_t)f->frame_height };
    VkVideoPictureResourceInfoKHR res[XEAV1_SURFACES];
    for (int i = 0; i < XEAV1_SURFACES; i++) res[i] = xevk_res(v, i, d->sf[i].w ? (VkExtent2D){ (uint32_t)d->sf[i].w, (uint32_t)d->sf[i].h } : ext);
    res[surf] = xevk_res(v, surf, ext);
    VkVideoDecodeAV1PictureInfoKHR api = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PICTURE_INFO_KHR, NULL, &pi, { 0 }, 0, (uint32_t)d->ntiles, d->tileOff, d->tileSize };
    StdVideoDecodeAV1ReferenceInfo rinfo[7]; VkVideoDecodeAV1DpbSlotInfoKHR rslot[7]; VkVideoReferenceSlotInfoKHR refs[7]; int nref = 0;
    for (int i = 0; i < 7; i++) {
        api.referenceNameSlotIndices[i] = -1;
        const bool want = !f->frame_is_intra || (f->primary_ref_frame != AV1_PRIMARY_REF_NONE && i == f->primary_ref_frame);
        const int k = want ? d->ref[f->ref_frame_idx[i]] : -1;
        if (k < 0) continue;
        api.referenceNameSlotIndices[i] = k;
        bool dup = false; for (int j = 0; j < nref; j++) if (refs[j].slotIndex == k) dup = true;
        if (dup) continue;
        ref_info(d, k, &rinfo[nref]);
        rslot[nref] = (VkVideoDecodeAV1DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_DPB_SLOT_INFO_KHR, NULL, &rinfo[nref] };
        refs[nref] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &rslot[nref], k, &res[k] };
        nref++;
    }
    // the frame's own slot information, kept for when it is a reference
    XeAv1Surf me = { f->upscaled_width, f->frame_height, f->frame_type, f->order_hint, { 0 }, 0, f->disable_frame_end_update_cdf, f->seg_enabled };
    for (int i = 0; i < 8; i++) { me.saved_order_hints[i] = f->order_hints[i]; if (f->ref_frame_sign_bias[i]) me.sign_bias |= 1 << i; }
    const XeAv1Surf old = d->sf[surf]; d->sf[surf] = me;
    StdVideoDecodeAV1ReferenceInfo cinfo; ref_info(d, surf, &cinfo);
    d->sf[surf] = old;
    VkVideoDecodeAV1DpbSlotInfoKHR cslot = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_DPB_SLOT_INFO_KHR, NULL, &cinfo };
    VkVideoReferenceSlotInfoKHR setup = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &cslot, surf, &res[surf] };
    VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &api, 0, VK_NULL_HANDLE, 0, 0, res[surf], &setup, (uint32_t)nref, refs };
    if (xevk_decode(v, &di, &d->engine_ms)) return -1;
    if (d->verbose)
        printf("  dec: surf %d type %d%s %dx%d q %d tiles %d refs %d refresh %02x hint %d, %.2f ms\n", surf, f->frame_type,
               f->show_frame ? "" : " (hidden)", f->upscaled_width, f->frame_height, f->base_q_idx, d->ntiles, nref,
               f->refresh_frame_flags, f->order_hint, d->engine_ms);
    d->sf[surf] = me;
    for (int i = 0; i < 8; i++) if (f->refresh_frame_flags & (1 << i)) d->ref[i] = surf;
    av1_end_frame(&d->st, f);
    if (!f->show_frame) return 0;
    push_out(d, surf, f->upscaled_width, f->frame_height);
    return 1;
}

int xeav1dec_tu(XeAv1Dec *d, const uint8_t *buf, size_t n)
{
    const int start = d->nout, r = tu(d, buf, n);
    if (r < 0) return r;
    // one picture per temporal unit: the last frame shown, i.e. the highest spatial layer (7.18, without output of all
    // layers); the frames shown before it in the unit go back
    while (d->nout - start > 1) {
        const int surf = d->out[start].surf;
        memmove(d->out + start, d->out + start + 1, sizeof d->out[0] * (size_t)(d->nout - start - 1)); d->nout--;
        bool held = false; for (int i = 0; i < d->nout; i++) if (d->out[i].surf == surf) held = true;
        if (!held) d->busy[surf] = false;
    }
    return r > 0 ? 1 : 0;
}

static int tu(XeAv1Dec *d, const uint8_t *buf, size_t n)
{
    int shown = 0;
    for (size_t pos = 0; pos < n;) {
        Av1Obu o; if (av1_obu(buf + pos, n - pos, &o)) { XERR("bad OBU at %zu of %zu", pos, n); return -1; }
        const uint8_t *pl = buf + pos + o.header_len;
        d->st.temporal_id = o.temporal_id; d->st.spatial_id = o.spatial_id;
        const uint8_t *tg = NULL; size_t tgn = 0;
        if (o.type == AV1_OBU_SEQUENCE_HEADER) {
            Av1Seq sq;
            if (av1_parse_sequence_header(&sq, pl, o.payload_len)) { XERR("sequence header error"); return -1; }
            const unsigned W = (unsigned)sq.max_frame_width_minus_1 + 1, H = (unsigned)sq.max_frame_height_minus_1 + 1;
            if (W > d->vk.maxExt.width || H > d->vk.maxExt.height || sq.bit_depth != d->bit_depth) {
                XERR("a sequence of %ux%u %d-bit in a %ux%u %d-bit session", W, H, sq.bit_depth, d->vk.maxExt.width, d->vk.maxExt.height, d->bit_depth);
                return -1;
            }
            if (!d->have_seq || memcmp(&sq, &d->st.seq, sizeof sq)) { d->st.seq = sq; d->seq_dirty = true; }
            d->have_seq = true;
        } else if (o.type == AV1_OBU_FRAME_HEADER || o.type == AV1_OBU_FRAME) {
            if (!d->have_seq) { XERR("frame before a sequence header"); return -1; }
            if (d->have_hdr && o.type == AV1_OBU_FRAME_HEADER) { pos += o.header_len + o.payload_len; continue; }   // a copy
            size_t hb;
            if (av1_parse_frame_header(&d->st, pl, o.payload_len, &d->f, &hb)) { XERR("frame header error"); return -1; }
            if (d->f.show_existing_frame) {
                const int sfc = d->ref[d->f.frame_to_show_map_idx];
                if (sfc < 0) {   // a frame left out (references never decoded): nothing to show
                    if (d->f.frame_type == AV1_KEY_FRAME) for (int i = 0; i < 8; i++) d->ref[i] = -1;
                    av1_end_frame(&d->st, &d->f);
                    d->nskipped++;
                    pos += o.header_len + o.payload_len; continue;
                }
                if (d->f.frame_type == AV1_KEY_FRAME) for (int i = 0; i < 8; i++) d->ref[i] = sfc;   // refreshes every slot (7.21)
                av1_end_frame(&d->st, &d->f);
                push_out(d, sfc, d->sf[sfc].w, d->sf[sfc].h); shown++;
            } else {
                d->have_hdr = true; d->bsN = 0; d->ntiles = 0;
                if (o.type == AV1_OBU_FRAME) { tg = pl + hb; tgn = o.payload_len - hb; }
            }
        } else if (o.type == AV1_OBU_TILE_GROUP && d->have_hdr) { tg = pl; tgn = o.payload_len; }
        if (tg) {
            static __thread Av1Tile tl[AV1_MAX_TILES]; int start; bool last;
            const int nt = av1_parse_tile_group(&d->f, tg, tgn, tl, AV1_MAX_TILES, &start, &last);
            if (nt < 0) { XERR("tile group error"); return -1; }
            for (int t = 0; t < nt; t++) {   // each tile's data, back to back in the bitstream buffer, in raster order
                const int k = tl[t].row * d->f.tile_cols + tl[t].col;
                if (d->bsN + tl[t].size + 64 > d->bsCap || k >= AV1_MAX_TILES) { XERR("frame too large"); return -1; }
                memcpy(d->bs + d->bsN, tg + tl[t].offset, tl[t].size);
                d->tileOff[k] = (uint32_t)d->bsN; d->tileSize[k] = (uint32_t)tl[t].size;
                d->bsN += tl[t].size; d->ntiles++;
            }
            if (last) {
                d->have_hdr = false;
                if (d->ntiles != d->f.tile_cols * d->f.tile_rows) { XERR("%d of %d tiles", d->ntiles, d->f.tile_cols * d->f.tile_rows); return -1; }
                const int r = decode_frame(d);
                if (r < 0) return -1;
                shown += r;
            }
        }
        pos += o.header_len + o.payload_len;
    }
    return shown;
}

int xeav1dec_read(XeAv1Dec *d, int surf, uint8_t *y, size_t ystride, uint8_t *uv, size_t uvstride, unsigned w, unsigned h)
{
    return xevk_read(&d->vk, surf, 0, 0, y, ystride, uv, uvstride, w, h);
}

int xeav1dec_open(XeAv1Dec *d, int bit_depth, unsigned maxW, unsigned maxH)
{
    memset(d, 0, sizeof *d);
    if (bit_depth != 8 && bit_depth != 10) { XERR("%d-bit is not supported (8 and 10 are)", bit_depth); return -1; }
    d->bit_depth = bit_depth; d->cur_surf = -1;
    for (int i = 0; i < 8; i++) d->ref[i] = -1;
    xevk_log = xeav1dec_log;
    VkVideoDecodeAV1ProfileInfoKHR prof = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PROFILE_INFO_KHR, NULL, STD_VIDEO_AV1_PROFILE_MAIN, VK_FALSE };
    VkVideoDecodeAV1CapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_CAPABILITIES_KHR };
    const XeVkCfg c = { "xeav1dec", VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR, &prof, &caps, "VK_KHR_video_decode_av1", NULL,
        bit_depth, maxW, maxH, XEAV1_SURFACES, 7 };
    if (xevk_open(&d->vk, &c)) { xeav1dec_close(d); return -1; }
    d->vk.prof.pNext = NULL;
    d->opened = true;
    d->bsCap = (size_t)maxW * maxH * 2 > (4u << 20) ? (size_t)maxW * maxH * 2 : (4u << 20);
    if (!(d->bs = malloc(d->bsCap))) { xeav1dec_close(d); return -1; }
    return 0;
}

void xeav1dec_close(XeAv1Dec *d)
{
    if (d->vk.dev || d->vk.inst) xevk_close(&d->vk);
    free(d->bs);
    memset(d, 0, sizeof *d);
}
