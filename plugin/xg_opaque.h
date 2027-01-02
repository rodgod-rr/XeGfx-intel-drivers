// xg_opaque.h - tells WindowServer which pieces of a Chromium page hide what is behind them (<wtl>, Chromium's GPU process only).
//
// The page's background is a layer as large as the window. WindowServer mixes it with what lies below, the window's own backdrop, though every
// point of it is opaque: twice the points for nothing, about 1.8 ms a frame on a UHD at 3840x2160. CALayer has a word for that, contentsOpaque,
// and WindowServer then leaves out what is below. Chromium does not say it, so it is worked out here from what was drawn, and only a proof counts:
//  - a pass that clears the whole surface to alpha 1 makes it opaque; one that clears to less makes it not opaque; one that loads leaves it as it was;
//  - a draw that mixes with ONE, 1 - source alpha (or writes no alpha) leaves an opaque point opaque;
//  - a draw that replaces the point must be a plain colour whose alpha is 1, read from the app's own buffers when the command buffer is
//    committed (xg_solid.h). Chromium empties a piece of a layer that is not opaque with just such a draw, of alpha 0;
//    The app fills most of those buffers with a copy: what each copy will have put there is kept (_opShadow), in the order of the commits;
//  - anything else that writes the surface - another kind of draw, a texture put in place, a copy, a kernel, the CPU - makes it not opaque.
// The answer is kept per IOSurface and goes to the layer with setContents:. NVMTL_LAYER_OPAQUE=0|1 for one process.
#ifndef XG_OPAQUE_H
#define XG_OPAQUE_H
#include "xg_solid.h"
#define NVMTL_OP_DRAWS 64
@interface NVMTLOpaqueNote : NSObject { @public NVMTLTexture *_tex; uint8_t _start, _bad; unsigned _n; NSMutableArray *_keep; NVMTLBuffer *_from, *_to; NSUInteger _so, _do, _len; uint8_t _fill;   // _start: 0 not opaque, 1 opaque, 2 as before
    struct { __unsafe_unretained NVMTLRenderPipelineState *ps; uint32_t first, count; __unsafe_unretained NVMTLBuffer *b[4]; NSUInteger off[4]; uint8_t slot[4], nb; } _d[NVMTL_OP_DRAWS]; } @end
@implementation NVMTLOpaqueNote @end
@interface NVMTLOpaquePlan : NSObject { @public xgs_plan _p; } @end
@implementation NVMTLOpaquePlan @end
@interface NVMTLOpaqueGone : NSObject { @public uint32_t _id; } @end   // hangs on the surface: with it goes what was known, ids are used again
static os_unfair_lock gOpLock = OS_UNFAIR_LOCK_INIT; static uint32_t gOpId[256]; static unsigned gOpN;   // the opaque ones
static _Atomic unsigned gOpYes, gOpNo;
static void nvmtl_op_say(uint32_t sid, BOOL yes) {
    os_unfair_lock_lock(&gOpLock); unsigned i = 0; while (i < gOpN && gOpId[i] != sid) i++;
    if (yes && i == gOpN && gOpN < 256) gOpId[gOpN++] = sid; else if (!yes && i < gOpN) gOpId[i] = gOpId[--gOpN];
    os_unfair_lock_unlock(&gOpLock);
}
static BOOL nvmtl_op_is(uint32_t sid) {
    os_unfair_lock_lock(&gOpLock); unsigned i = 0; while (i < gOpN && gOpId[i] != sid) i++; const BOOL y = i < gOpN; os_unfair_lock_unlock(&gOpLock); return y;
}
@implementation NVMTLOpaqueGone - (void)dealloc { nvmtl_op_say(_id, NO); } @end
static BOOL nvmtl_rw_chromium(void);
static BOOL nvmtl_op_on(void) {
    static int on = -1; if (on < 0) { const char *v = getenv("NVMTL_LAYER_OPAQUE"); on = nvmtl_rw_chromium() && class_respondsToSelector(objc_getClass("CALayer"), sel_registerName("setContentsOpaque:")) && (v && *v ? *v != '0' : nvmtl_op_default()); }
    return on;
}
// A write that no pass accounts for.
static void nvmtl_op_wrote(NVMTLCommandBuffer *cb, NVMTLTexture *r) {
    if (!nvmtl_op_on()) return;
    if (!cb) { nvmtl_op_say(IOSurfaceGetID(r->_surf), NO); return; }
    NVMTLOpaqueNote *n = [NVMTLOpaqueNote new]; n->_tex = r; if (!cb->_opNotes) cb->_opNotes = [NSMutableArray new]; [cb->_opNotes addObject:n];
}
// Bytes only the CPU writes, readable here.
static BOOL nvmtl_op_plain(NVMTLBuffer *b) { return b && b->_b.map && b->_storage != MTLStorageModePrivate && !b->_gpuWrote && !b->_swc && !b->_aliased; }
static BOOL nvmtl_op_follows(id src, NVMTLBuffer *d) { return nvmtl_op_on() && (!src || ([src isKindOfClass:[NVMTLBuffer class]] && nvmtl_op_plain(src))) && d->_storage == MTLStorageModePrivate && !d->_gpuWrote && !d->_aliased && d->_b.size <= 1u << 20; }
static void nvmtl_op_blit(id src, id dst) { if ([dst isKindOfClass:[NVMTLBuffer class]] && !nvmtl_op_follows(src, dst)) ((NVMTLBuffer *)dst)->_gpuWrote = YES; }
static void nvmtl_op_copy(NVMTLCommandBuffer *cb, NVMTLBuffer *s, NSUInteger so, NVMTLBuffer *d, NSUInteger dof, NSUInteger len, uint8_t fill) {   // s nil: filled with a byte
    if (!nvmtl_op_follows(s, d)) return;
    if ((s && (so > s->_b.size || len > s->_b.size - so)) || dof > d->_b.size || len > d->_b.size - dof) { d->_gpuWrote = YES; return; }
    NVMTLOpaqueNote *n = [NVMTLOpaqueNote new]; n->_from = s; n->_to = d; n->_so = so; n->_do = dof; n->_len = len; n->_fill = fill; if (!cb->_opNotes) cb->_opNotes = [NSMutableArray new]; [cb->_opNotes addObject:n];
}
// The pass that begins on it, right after nvmtl_surf_dirty() noted it as a write.
static NVMTLOpaqueNote *nvmtl_op_pass(NVMTLCommandBuffer *cb, NVMTLTexture *r, NVMTLTexture *view, MTLRenderPassDescriptor *d) {
    if (!nvmtl_op_on()) return nil;
    NVMTLOpaqueNote *n = cb->_opNotes.lastObject; if (!n || n->_tex != r) return nil;
    MTLRenderPassColorAttachmentDescriptor *c = d.colorAttachments[0]; nvk_image *im = [r nvi]; const NSUInteger rw = d.renderTargetWidth, rh = d.renderTargetHeight;
    n->_start = c.loadAction == MTLLoadActionLoad ? 2 : c.loadAction == MTLLoadActionClear && c.clearColor.alpha >= 1 && (!rw || rw >= im->w) && (!rh || rh >= im->h) ? 1 : 0;
    n->_bad = c.storeAction != MTLStoreActionStore || view.swizzle.alpha != MTLTextureSwizzleAlpha || view.pixelFormat == MTLPixelFormatA8Unorm || IOSurfaceGetPlaneCount(r->_surf) || c.level || c.slice || c.depthPlane;
    return n;
}
// 1 leaves an opaque point opaque, 2 does not, 3 has to be worked out (_opPlan).
static uint8_t nvmtl_op_kind(NVMTLRenderPipelineState *p) {
    if (p->_opKind) return p->_opKind;
    uint8_t k = 2; MTLRenderPipelineDescriptor *d = p->_descriptor; MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
    if (!d || p->_p.tess || p->_a8mask || d.alphaToOneEnabled) k = 2;
    else if (!(c.writeMask & MTLColorWriteMaskAlpha)) k = 1;
    else if (d.alphaToCoverageEnabled) k = 2;
    else if (c.blendingEnabled) k = c.alphaBlendOperation == MTLBlendOperationAdd && ((c.destinationAlphaBlendFactor == MTLBlendFactorOneMinusSourceAlpha && c.sourceAlphaBlendFactor == MTLBlendFactorOne)
        || (c.destinationAlphaBlendFactor == MTLBlendFactorOne && (c.sourceAlphaBlendFactor == MTLBlendFactorZero || c.sourceAlphaBlendFactor == MTLBlendFactorOne))) ? 1 : 2;
    else {
        NVMTLFunction *vf = p->_linkedVert ?: (id)d.vertexFunction, *ff = p->_linkedFrag ?: (id)d.fragmentFunction; NVMTLOpaquePlan *o = [NVMTLOpaquePlan new]; int r = XGS_UNKNOWN;
        if ([vf isKindOfClass:[NVMTLFunction class]] && [ff isKindOfClass:[NVMTLFunction class]]) r = xg_solid_plan(vf->_spirv.bytes, vf->_spirv.length, ff->_spirv.bytes, ff->_spirv.length, &o->_p);
        if (r == XGS_OPAQUE) k = 1; else if (r == XGS_PLAN && __builtin_popcount(o->_p.slots) <= 4) { p->_opPlan = o; k = 3; }
        static _Atomic unsigned said; if (atomic_fetch_add(&said, 1) < 12) nvlog("opaque layers: a draw that replaces what is there %s", k == 1 ? "is always opaque" : k == 3 ? "is worked out at the commit" : r == XGS_IMAGE ? "reads a texture: not opaque" : "cannot be worked out: not opaque");
    }
    p->_opKind = k; return k;
}
static void nvmtl_op_draw(NVMTLRenderCommandEncoder *e, NSUInteger first, NSUInteger count) {
    NVMTLOpaqueNote *n = e->_opNote; if (!n || n->_bad || !count) return;
    NVMTLRenderPipelineState *p = e->_ps; const uint8_t k = p ? nvmtl_op_kind(p) : 2; if (k == 1) return;
    if (k == 2 || n->_n >= NVMTL_OP_DRAWS || count > 256 || first > 0x7fffffff) { n->_bad = 1; return; }
    typeof(n->_d[0]) *q = &n->_d[n->_n]; NVMTLOpaquePlan *o = p->_opPlan; q->ps = p; q->first = (uint32_t)first; q->count = (uint32_t)count; q->nb = 0; if (!n->_keep) n->_keep = [NSMutableArray new];
    for (uint32_t m = o->_p.slots; m; m &= m - 1) { const int s = __builtin_ctz(m); NVMTLBuffer *b = s < NVMTL_NBUFAT ? e->_vbufAt[s] : nil; if (!b || (b->_storage == MTLStorageModePrivate ? b->_gpuWrote : !nvmtl_op_plain(b))) { n->_bad = 1; return; }
        q->slot[q->nb] = (uint8_t)s; q->b[q->nb] = b; q->off[q->nb++] = e->_vbufOff[s]; [n->_keep addObject:b]; }
    [n->_keep addObject:p]; n->_n++;
}
typedef struct { NVMTLOpaqueNote *__unsafe_unretained n; unsigned i; } nvmtl_op_at;
static int nvmtl_op_read(void *ctx, unsigned slot, uint64_t off, void *to, unsigned bytes) {
    const nvmtl_op_at *a = ctx;
    for (int k = 0; k < a->n->_d[a->i].nb; k++) if (a->n->_d[a->i].slot[k] == slot) { NVMTLBuffer *b = a->n->_d[a->i].b[k]; const uint64_t at = a->n->_d[a->i].off[k];
        if (b->_gpuWrote || at > b->_b.size || off > b->_b.size - at || bytes > b->_b.size - at - off) return 0;
        const BOOL own = b->_storage == MTLStorageModePrivate; int ok = 1;
        if (own) { @synchronized (b) { if ((ok = b->_opShadow && [b->_opKnown containsIndexesInRange:NSMakeRange(at + off, bytes)])) memcpy(to, (const uint8_t *)b->_opShadow.bytes + at + off, bytes); } }
        else memcpy(to, (const uint8_t *)b->_b.map + at + off, bytes);
        return ok; }
    return 0;
}
static void nvmtl_op_commit(NVMTLCommandBuffer *cb) {
    if (!cb->_opNotes) return;
    for (NVMTLOpaqueNote *n in cb->_opNotes) {
        if (n->_to) { NVMTLBuffer *d = n->_to; if (d->_gpuWrote) continue; if (n->_from && n->_from->_gpuWrote) { d->_gpuWrote = YES; continue; }
            @synchronized (d) { if (!d->_opShadow) { d->_opShadow = [NSMutableData dataWithLength:d->_b.size]; d->_opKnown = [NSMutableIndexSet new]; }
                if (n->_len && d->_opShadow) { uint8_t *to = (uint8_t *)d->_opShadow.mutableBytes + n->_do; if (n->_from) memcpy(to, (const uint8_t *)n->_from->_b.map + n->_so, n->_len); else memset(to, n->_fill, n->_len); [d->_opKnown addIndexesInRange:NSMakeRange(n->_do, n->_len)]; } }
            continue; }
        const uint32_t sid = IOSurfaceGetID(n->_tex->_surf); BOOL y = !n->_bad && (n->_start == 1 || (n->_start == 2 && nvmtl_op_is(sid)));
        for (unsigned i = 0; y && i < n->_n; i++) for (uint32_t j = 0; y && j < n->_d[i].count; j++) { nvmtl_op_at a = { n, i }; y = xg_solid_opaque(&n->_d[i].ps->_opPlan->_p, n->_d[i].first + j, nvmtl_op_read, &a) != 0; }
        if (y) { static const void *const key = &key; id s = (__bridge id)n->_tex->_surf; if (!objc_getAssociatedObject(s, key)) { NVMTLOpaqueGone *g = [NVMTLOpaqueGone new]; g->_id = sid; objc_setAssociatedObject(s, key, g, OBJC_ASSOCIATION_RETAIN); } }
        nvmtl_op_say(sid, y);
        if (nvmtl_op_log()) nvlog_every("opaque layers: surface %u %ux%u starts %d, spoilt %d, %u draws worked out: %d", sid, [n->_tex nvi]->w, [n->_tex nvi]->h, n->_start, n->_bad, n->_n, y);
    }
    cb->_opNotes = nil;
}
// With setContents:, on the caller's own transaction. Only a layer that was told so before is told otherwise.
static void nvmtl_op_layer(id layer, id what) {
    if (!nvmtl_op_on()) return;
    static const void *const key = &key; const BOOL y = what && CFGetTypeID((__bridge CFTypeRef)what) == IOSurfaceGetTypeID() && nvmtl_op_is(IOSurfaceGetID((__bridge IOSurfaceRef)what)), was = objc_getAssociatedObject(layer, key) != nil;
    const unsigned k = atomic_fetch_add(y ? &gOpYes : &gOpNo, 1) + 1; if (!(k & (k - 1))) nvlog("opaque layers: %u given as opaque, %u not", atomic_load(&gOpYes), atomic_load(&gOpNo));
    if (y == was) return;
    objc_setAssociatedObject(layer, key, y ? @YES : nil, OBJC_ASSOCIATION_RETAIN); ((void (*)(id, SEL, BOOL))objc_msgSend)(layer, sel_registerName("setContentsOpaque:"), y);
}
#endif
