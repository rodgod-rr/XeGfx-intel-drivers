// xg_srcdraw.h - which draws read a window at another size (<wtl>). Included by NVMTLObjects.m; the copies are xg_srctile.h.
//
// What makes a linear window slow on a UHD is one thing: a sample that falls between two rows. 3840x2160 drawn point for point takes 3.0 ms, moved by
// half a point sideways 3.1, by a hundredth of a point down 12.5, two rows shorter 11.5; a tiled image 2.6 to 2.9 in every case. And only when the
// rows are a multiple of 1024 bytes apart, as if two neighbours took each other's place in the sampler's cache: at 1600 rows 3584 points wide 7.7 ms a
// frame, 3648 3.4, 3824 3.4, 3840 7.4; the copy brings those to 5.0 when the window changes in every frame, and would make the others slower. So the draw's
// vertices are read, as they are when it is recorded: Core Animation has written them by then, and a wrong guess only costs time.
#define XG_SRC_MIN 1500000   // points of a window worth a copy: 1536x900 is even, 2048x1100 gains a tenth, 2560x1440 a third
#define XG_SRC_ROW 1024
static void nvmtl_src_slot(NVMTLRenderCommandEncoder *e, NVMTLTexture *nt, NSUInteger i) {   // bound at fragment index i
    if (i >= 16) return;
    e->_srcCand &= (uint16_t)~(1u << i);
    if (i != 3 && i != 4) return;   // the images of Core Animation's shaders
    NVMTLTexture *r = nt->_parent ?: nt; if (!r->_surf || !r->_hostImg) return;
    nvk_image *ti = [nt nvi]; if (!ti->linear || ti->bpp != 4 || (uint64_t)ti->w * ti->h < XG_SRC_MIN || ![r nvi]->lin_pitch || [r nvi]->lin_pitch % XG_SRC_ROW || ti->mips > 1 || ti->layers > 1 || ti->mtl_type != 2 || nt->_tbView || nt->_stex) return;
    if (nt == r ? [nt nvsampleview] != ti->view : (nt->_fmt != r->_fmt || nt->_swzView || r->_swzView || nt->_baseLevel || nt->_baseSlice || nt.textureType != r.textureType)) return;
    if ((e->_target && (e->_target->_parent ?: e->_target) == r) || !nvmtl_vk_src_on() || [e->_cb->_surfDirty containsObject:r]) return;
    e->_srcTex[i] = nt; e->_srcCand |= (uint16_t)(1u << i);
}
// Bits 3 and 4: the fragment shader reads its texture of that index, by a binding of its own (own: those of the stage) or by the number of it in the
// address table, entry 2 * NVMTL_NBUF + index (nvmtl_vk.c), which is how these shaders do.
static uint8_t nvmtl_src_reads(NVMTLFunction *f, uint64_t own) {
    uint8_t k = (uint8_t)(own >> 32) & (1u << 3 | 1u << 4); if (![f isKindOfClass:[NVMTLFunction class]] || f->_spirv.length < 20) return k ?: 1u << 3;
    const uint32_t *w = f->_spirv.bytes; const size_t n = f->_spirv.length / 4; uint32_t id[2][8]; unsigned got[2] = { 0, 0 };
    for (size_t i = 5; i < n && w[i] >> 16; i += w[i] >> 16) { const uint32_t c = w[i] >> 16, op = w[i] & 0xffff; if (i + c > n) break;
        if (op == 43 && c == 4 && (w[i + 3] == 67 || w[i + 3] == 68)) { const int j = w[i + 3] == 68; if (got[j] < 8) id[j][got[j]++] = w[i + 2]; }
        if ((op == 65 || op == 66) && c > 4) for (int j = 0; j < 2; j++) for (unsigned q = 0; q < got[j]; q++) for (uint32_t o = 4; o < c; o++) if (w[i + o] == id[j][q]) k |= (uint8_t)(1u << (3 + j)); }   // the entry is a pair of words
    return k;
}
// Bit 0 known, bit 1 its vertices are Core Animation's (position in points, two texture coordinates), bits 3 and 4 the images its fragment shader reads.
static uint8_t nvmtl_src_pipeline(NVMTLRenderPipelineState *p) {
    if (p->_srcKind) return p->_srcKind;
    uint8_t k = 1; MTLVertexDescriptor *v = p->_descriptor.vertexDescriptor;
    if ([p->_vname isEqualToString:@"fixed_vert_lph_spc"] && v.attributes[0].format == MTLVertexFormatFloat4 && v.attributes[1].format == MTLVertexFormatFloat2 && v.attributes[2].format == MTLVertexFormatFloat2
        && v.attributes[0].bufferIndex == 1 && v.attributes[1].bufferIndex == 1 && v.attributes[2].bufferIndex == 1 && v.layouts[1].stride >= 32 && v.layouts[1].stepFunction == MTLVertexStepFunctionPerVertex) {
        k |= 2;
        k |= nvmtl_src_reads((NVMTLFunction *)p->_descriptor.fragmentFunction, p->_p.gmask2_ok ? p->_p.gmask2[1][0] : p->_p.gmask_ok ? p->_p.gmask[1][0] : 0);
    }
    p->_srcKind = k; return k;
}
// 1 when the draw takes samples between the rows of an image h rows high; *part the share of the image it reads.
static int nvmtl_src_between(NVMTLRenderCommandEncoder *e, NVMTLBuffer *ib, NSUInteger off, NSUInteger count, BOOL is32, NSInteger base, int uv, uint32_t h, double *part) {
    NVMTLBuffer *vb = e->_vbufAt[1], *mb = e->_vbufAt[2]; if (!vb || !mb || count < 3 || count > 3072 || ((e->_vstrideSet >> 1) & 1)) return 0;
    if (((ib ? ib->_ropt : 0) | vb->_ropt | mb->_ropt) & MTLResourceStorageModePrivate) return 0;
    const uint8_t *ip = ib ? [ib contents] : NULL, *vp = [vb contents], *mp = [mb contents]; const NSUInteger vo = e->_vbufOff[1], mo = e->_vbufOff[2];
    if (!vp || !mp || (ib && (!ip || off + count * (is32 ? 4 : 2) > ib->_b.size)) || vo >= vb->_b.size || mo + 64 > mb->_b.size) return 0;
    MTLVertexDescriptor *vd = e->_ps->_descriptor.vertexDescriptor; const NSUInteger st = vd.layouts[1].stride, ao = vd.attributes[0].offset, uo = vd.attributes[uv].offset, need = MAX(ao + 16, uo + 8); const uint64_t room = vb->_b.size - vo;
    float m[16]; memcpy(m, mp + mo, sizeof m); const float vx = e->_hasVP ? e->_vp[0] : 0, vy = e->_hasVP ? e->_vp[1] : 0, vw = e->_hasVP ? e->_vp[2] : e->_pass.w, vh = e->_hasVP ? e->_vp[3] : e->_pass.h;
    double lo[4] = { 1e30, 1e30, 1e30, 1e30 }, hi[4] = { -1e30, -1e30, -1e30, -1e30 }, top = 0, bot = 0; uint32_t was = UINT32_MAX;
    for (NSUInteger i = 0; i < count; i++) {
        uint32_t x; if (!ib) x = (uint32_t)i; else if (is32) memcpy(&x, ip + off + 4 * i, 4); else { uint16_t s; memcpy(&s, ip + off + 2 * i, 2); x = s; }
        if (x == was) continue; was = x;
        const int64_t v = (int64_t)x + base; if (v < 0 || (uint64_t)v * st + need > room) return 0;
        float a[4], t[2], r[4]; memcpy(a, vp + vo + (size_t)v * st + ao, 16); memcpy(t, vp + vo + (size_t)v * st + uo, 8);
        for (int k = 0; k < 4; k++) r[k] = m[k] * a[0] + m[4 + k] * a[1] + m[8 + k] * a[2] + m[12 + k] * a[3];
        if (!(r[3] > 1e-4f) || !isfinite(t[0]) || !isfinite(t[1])) return 0;
        const double q[4] = { vx + (r[0] / r[3] + 1.0) * .5 * vw, vy + (1.0 - r[1] / r[3]) * .5 * vh, t[0], t[1] };
        if (q[1] < lo[1]) top = q[3]; if (q[1] > hi[1]) bot = q[3];
        for (int k = 0; k < 4; k++) { lo[k] = MIN(lo[k], q[k]); hi[k] = MAX(hi[k], q[k]); }
    }
    const double dw = hi[0] - lo[0], dh = hi[1] - lo[1]; if (!(dw >= 1) || !(dh >= 1) || lo[2] < -.01 || lo[3] < -.01 || hi[2] > 1.01 || hi[3] > 1.01) return 0;
    // what of it is drawn
    double cx0 = MAX(lo[0], 0), cy0 = MAX(lo[1], 0), cx1 = MIN(hi[0], (double)e->_pass.w), cy1 = MIN(hi[1], (double)e->_pass.h);
    if (e->_hasSC) { cx0 = MAX(cx0, (double)e->_sc[0]); cy0 = MAX(cy0, (double)e->_sc[1]); cx1 = MIN(cx1, (double)e->_sc[0] + e->_sc[2]); cy1 = MIN(cy1, (double)e->_sc[1] + e->_sc[3]); }
    if (cx1 <= cx0 || cy1 <= cy0) return 0;
    *part = (hi[2] - lo[2]) * (hi[3] - lo[3]) * (cx1 - cx0) / dw * (cy1 - cy0) / dh;
    const double r0 = top * h, r1 = bot * h, rows = fabs(r1 - r0), at = r1 >= r0 ? r0 - lo[1] : r0 + lo[1];   // the row at the top edge and at the bottom one
    return fabs(rows - dh) > 1. / 256 || fabs(at - round(at)) > 1. / 256;
}
// ib nil: the vertices from `base` on, in their order.
static void nvmtl_src_draw(NVMTLRenderCommandEncoder *e, NVMTLBuffer *ib, NSUInteger off, NSUInteger count, BOOL is32, NSInteger base) {
    const uint8_t k = nvmtl_src_pipeline(e->_ps); if (!(k & 2)) return;
    for (uint32_t i = 3; i <= 4; i++) {
        if (!(e->_srcCand & k & (1u << i))) continue;
        NVMTLTexture *nt = e->_srcTex[i], *r = nt->_parent ?: nt; nvk_image *ti = [nt nvi]; double part = 0;
        if (!nvmtl_src_between(e, ib, off, count, is32, base, (int)i - 2, ti->h, &part)) continue;
        if (part < .3 && (part * ti->w * ti->h < 60000 || !nvmtl_vk_src_has(r->_surf))) continue;   // a copy takes the whole window: 0.28 ns a point, against 1.2 saved in what is read
        nvk_image *im = nvmtl_vk_src_get(&e->_cb->_c, ti, r->_surf, (uint32_t)r->_plane); if (!im) continue;
        if (nvmtl_hz_bind_texture(&e->_cb->_c, im, 1, NVMTL_SET_FRAGMENT, i, im->view)) { nvlog("window at another size: bind FAILED"); continue; }
        e->_srcCand &= (uint16_t)~(1u << i);   // stays until the app binds something there: it holds the same pixels
    }
}
