/* xg_solid.h - where a plain draw's alpha comes from. Pure C, checked by chromium/prova/liso with ASAN and truncated input.

   A fragment shader without a texture that writes what the vertex shader gives it draws one plain colour, and Skia's Graphite (Chromium,
   Electron) keeps that colour in a buffer: word k of the instance names a record, the record begins with the colour. xg_solid_plan() follows
   the alpha from the output back to constants, the instance number and words of the vertex stage's buffers; xg_solid_opaque() works it out
   from the buffers as they are at the commit. Anything it does not know gives "unknown", which the caller takes for "not opaque". */
#ifndef XG_SOLID_H
#define XG_SOLID_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { XGS_UNKNOWN = 0, XGS_PLAN = 1, XGS_OPAQUE = 2, XGS_IMAGE = 3 };   // no idea; run the plan; always opaque; the shader reads an image
enum { XGS_K = 1, XGS_INST, XGS_READ, XGS_ADD, XGS_SUB, XGS_MUL, XGS_AND, XGS_OR, XGS_SHL, XGS_SHR, XGS_CUT, XGS_SEXT };
typedef struct { uint8_t op, bits; uint16_t a, b; uint64_t k; } xgs_node;   // READ: slot k, at the offset a, of bits
typedef struct { uint16_t n, out; uint32_t slots; xgs_node v[64]; } xgs_plan;
typedef struct { const uint32_t *w; size_t n; uint32_t bound; uint32_t *def; uint8_t *seen; uint32_t *seq; uint32_t main; int images, bad; } xgs_mod;   // def: word of each id; seq: order along the path every run takes, 0 off it
typedef struct { uint32_t i[6]; int n; } xgs_path;
typedef struct { xgs_mod *m; xgs_plan *p; uint32_t loc; int asked, deep; } xgs_ctx;
#define XGS_OP(m, id) ((id) < (m)->bound && (m)->def[id] ? (m)->w[(m)->def[id]] & 0xffffu : 0u)
#define XGS_I(m, id) ((m)->w + (m)->def[id])
#define XGS_N(m, id) ((m)->w[(m)->def[id]] >> 16)

static void xgs_close(xgs_mod *m) { free(m->def); free(m->seq); memset(m, 0, sizeof *m); }
static int xgs_open(xgs_mod *m, const uint32_t *w, size_t n)
{
    memset(m, 0, sizeof *m); if (!w || n < 5 || w[0] != 0x07230203u || !w[3] || w[3] > (1u << 20) || n > (1u << 24)) return 0;
    m->w = w; m->n = n; m->bound = w[3]; m->def = (uint32_t *)calloc(m->bound, 4); m->seq = (uint32_t *)calloc(n, 4); if (!m->def || !m->seq) { xgs_close(m); return 0; }
    size_t fn = 0, end = 0;
    for (size_t i = 5; i < n;) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; uint32_t r = 0;
        if (!wc || i + wc > n) goto no;
        if (op == 54) { if (fn || wc != 5) goto no; fn = i; }   // one function
        if (op == 56) end = i;
        if (op == 87 || (op >= 88 && op <= 98) || op == 86) m->images = 1;
        if (op == 1 || op == 12 || (op >= 41 && op <= 52) || op == 54 || op == 55 || op == 57 || op == 59 || op == 60 || op == 61 || (op >= 65 && op <= 70) || (op >= 77 && op <= 84) || (op >= 86 && op <= 98) || (op >= 100 && op <= 107)
            || (op >= 109 && op <= 216 && op != 206) || op == 245 || op == 400) r = wc >= 3 ? w[i + 2] : 0;
        else if ((op >= 19 && op <= 38) || op == 248) r = wc >= 2 ? w[i + 1] : 0;
        if (r) { if (r >= m->bound || m->def[r]) goto no; m->def[r] = (uint32_t)i; }
        i += wc;
    }
    if (!fn || !end) goto no;
    {   // the blocks every run goes through: from the first, over each selection to where it ends
        size_t i = fn + 5; uint32_t s = 0, merge = 0, hops = 0;
        while (i < end) {
            const uint32_t op = w[i] & 0xffffu; m->seq[i] = ++s;
            if (op == 246) break;                       // a loop: nothing after it is followed
            if (op == 247) merge = w[i + 1];
            if (op == 249 || op == 250 || op == 251) {
                const uint32_t to = merge ? merge : op == 249 ? w[i + 1] : 0; merge = 0;
                if (!to || XGS_OP(m, to) != 248 || ++hops > 4096 || m->seq[m->def[to]]) break;
                i = m->def[to]; continue;
            }
            if (op == 253 || op == 254 || op == 252 || op == 255) break;
            i += w[i] >> 16;
        }
    }
    return 1;
no: xgs_close(m); return 0;
}
static int xgs_deco(const xgs_mod *m, uint32_t id, uint32_t what, uint32_t *v)   // OpDecorate
{
    for (size_t i = 5; i < m->n; i += m->w[i] >> 16) { const uint32_t op = m->w[i] & 0xffffu; if (op == 54) break; if (op == 71 && (m->w[i] >> 16) >= 3 && m->w[i + 1] == id && m->w[i + 2] == what) { if (v) { if ((m->w[i] >> 16) < 4) return 0; *v = m->w[i + 3]; } return 1; } }
    return 0;
}
static int xgs_member(const xgs_mod *m, uint32_t id, uint32_t k, uint32_t *off)   // its Offset
{
    for (size_t i = 5; i < m->n; i += m->w[i] >> 16) { const uint32_t op = m->w[i] & 0xffffu; if (op == 54) break; if (op == 72 && (m->w[i] >> 16) >= 5 && m->w[i + 1] == id && m->w[i + 2] == k && m->w[i + 3] == 35) { *off = m->w[i + 4]; return 1; } }
    return 0;
}
static int xgs_const(const xgs_mod *m, uint32_t id, uint64_t *v)
{
    if (XGS_OP(m, id) == 46) { *v = 0; return 1; }
    if (XGS_OP(m, id) != 43) return 0;
    const uint32_t wc = XGS_N(m, id); if (wc != 4 && wc != 5) return 0;
    *v = XGS_I(m, id)[3] | (wc == 5 ? (uint64_t)XGS_I(m, id)[4] << 32 : 0); return 1;
}
static uint32_t xgs_bits(const xgs_mod *m, uint32_t type) { const uint32_t op = XGS_OP(m, type); return op == 21 || op == 22 ? XGS_I(m, type)[2] : 0; }   // of a scalar
static uint32_t xgs_type(const xgs_mod *m, uint32_t id) { return XGS_OP(m, id) >= 1 && XGS_OP(m, id) != 248 && XGS_N(m, id) >= 3 ? XGS_I(m, id)[1] : 0; }
static int xgs_add(xgs_ctx *c, uint8_t op, uint8_t bits, int a, int b, uint64_t k)
{
    xgs_plan *p = c->p; if (a < 0 || b < 0) return -1;
    for (int i = 0; i < p->n; i++) if (p->v[i].op == op && p->v[i].bits == bits && p->v[i].a == a && p->v[i].b == b && p->v[i].k == k) return i;
    if (p->n >= 64) return -1;
    p->v[p->n] = (xgs_node){ op, bits, (uint16_t)a, (uint16_t)b, k }; return p->n++;
}
static int xgs_value(xgs_ctx *c, uint32_t id, xgs_path at);
// The steps of an access chain from its base, as ids. Chains on chains are not followed.
static uint32_t xgs_chain(const xgs_mod *m, uint32_t ptr, const uint32_t **ix, int *n)
{
    *n = 0; if (XGS_OP(m, ptr) != 65 && XGS_OP(m, ptr) != 66) return ptr;
    *ix = XGS_I(m, ptr) + 4; *n = (int)XGS_N(m, ptr) - 4; return *n < 0 ? 0 : XGS_I(m, ptr)[3];
}
// A word of the buffer at a slot: base points to it, ix are the steps from there, at the rest of the way.
static int xgs_word(xgs_ctx *c, uint32_t base, const uint32_t *ix, int n, xgs_path at, uint64_t slot)
{
    const xgs_mod *m = c->m;
    uint32_t ty = xgs_type(m, base); if (XGS_OP(m, ty) != 32) return -1; ty = XGS_I(m, ty)[3];
    int off = xgs_add(c, XGS_K, 64, 0, 0, 0);
    for (int q = 0; q < n + at.n; q++) {
        const uint32_t op = XGS_OP(m, ty); uint64_t x = 0; const int k = q < n ? xgs_const(m, ix[q], &x) : (x = at.i[q - n], 1); uint32_t s = 0;
        if (off < 0) return -1;
        if (op == 30) { if (!k || x + 2 >= XGS_N(m, ty) || !xgs_member(m, ty, (uint32_t)x, &s)) return -1; off = xgs_add(c, XGS_ADD, 64, off, xgs_add(c, XGS_K, 64, 0, 0, s), 0); ty = XGS_I(m, ty)[2 + x]; continue; }
        if (op == 28 || op == 29) { if (!xgs_deco(m, ty, 6, &s)) return -1; ty = XGS_I(m, ty)[2]; }
        else if (op == 23) { if (k && x >= XGS_I(m, ty)[3]) return -1; ty = XGS_I(m, ty)[2]; s = xgs_bits(m, ty) / 8; }
        else return -1;
        if (k) off = xgs_add(c, XGS_ADD, 64, off, xgs_add(c, XGS_K, 64, 0, 0, x * s), 0);
        else { const xgs_path none = { { 0 }, 0 }; const int v = xgs_value(c, ix[q], none); if (v < 0) return -1; off = xgs_add(c, XGS_ADD, 64, off, xgs_add(c, XGS_MUL, 64, v, xgs_add(c, XGS_K, 64, 0, 0, s), 0), 0); }
    }
    const uint32_t b = xgs_bits(m, ty); if (off < 0 || (b != 16 && b != 32)) return -1;
    c->p->slots |= 1u << slot; return xgs_add(c, XGS_READ, (uint8_t)b, off, 0, slot);
}
static int xgs_load(xgs_ctx *c, uint32_t id, xgs_path at)
{
    xgs_mod *m = c->m; const uint32_t *i = XGS_I(m, id); const uint32_t *ix = NULL; int n = 0;
    if (XGS_N(m, id) < 4 || (XGS_N(m, id) > 4 && (i[4] & 1))) return -1;   // not a volatile one
    const uint32_t base = xgs_chain(m, i[3], &ix, &n), bop = XGS_OP(m, base); if (!bop) return -1;
    if (bop == 59) {
        const uint32_t sc = XGS_I(m, base)[3]; uint32_t v = 0;
        if (sc == 1) {
            if (n || at.n) { if (n || at.n != 1) return -1; if (c->asked) { if (c->loc != ~0u) return -1; if (xgs_deco(m, base, 11, NULL) || xgs_deco(m, base, 31, NULL) || !xgs_deco(m, base, 30, &v)) return -1; c->loc = v * 4 + at.i[0]; return -2; } return -1; }
            if (c->asked || !xgs_deco(m, base, 11, &v) || v != 43 || xgs_bits(m, i[1]) != 32) return -1;   // the instance number, base included
            return xgs_add(c, XGS_INST, 32, 0, 0, 0);
        }
        if (sc == 12 || sc == 2) {   // a buffer by its binding, the vertex stage's set being 0 and the binding the slot
            uint32_t set, bind; if (c->asked || !n || !xgs_deco(m, base, 34, &set) || set || !xgs_deco(m, base, 33, &bind) || bind > 30) return -1;
            return xgs_word(c, base, ix, n, at, bind);
        }
        if (sc != 7) return -1;
        if (!m->seq[m->def[id]]) return -1;   // the shader's own variable: the last store before, all of them on the path of every run
        uint32_t best = 0, bs = 0; const uint32_t me = m->seq[m->def[id]];
        for (size_t k = 5; k < m->n; k += m->w[k] >> 16) {
            const uint32_t op = m->w[k] & 0xffffu, wc = m->w[k] >> 16; const uint32_t *jx = NULL; int jn = 0;
            if (op != 62) { if (op == 57 || op == 63) for (uint32_t q = 1; q < wc; q++) if (m->w[k + q] == base) return -1; continue; }
            if (wc < 3 || xgs_chain(m, m->w[k + 1], &jx, &jn) != base) continue;
            int same = 1; for (int q = 0; q < jn && q < n && same == 1; q++) { uint64_t x, y; if (!xgs_const(m, jx[q], &x) || !xgs_const(m, ix[q], &y)) return -1; same = x == y; }
            if (!same) continue;
            if (!m->seq[k]) return -1;
            if (m->seq[k] < me && m->seq[k] > bs) { bs = m->seq[k]; best = (uint32_t)k; if (jn > n) best = 0; }
        }
        if (!best) return -1;
        { const uint32_t *jx = NULL; int jn = 0; xgs_path p = { { 0 }, 0 }; xgs_chain(m, m->w[best + 1], &jx, &jn);
          for (int q = jn; q < n; q++) { uint64_t x; if (p.n >= 6 || !xgs_const(m, ix[q], &x)) return -1; p.i[p.n++] = (uint32_t)x; }
          for (int q = 0; q < at.n; q++) { if (p.n >= 6) return -1; p.i[p.n++] = at.i[q]; }
          return xgs_value(c, m->w[best + 2], p); }
    }
    if (bop != 120 || c->asked || !n) return -1;
    // a buffer by its address: the address is an entry of the table of the stage's buffers
    const uint32_t from = XGS_N(m, base) == 4 ? XGS_I(m, base)[3] : 0; if (XGS_OP(m, from) != 61 || XGS_N(m, from) != 4) return -1;
    const uint32_t *rx = NULL; int rn = 0; const uint32_t rt = xgs_chain(m, XGS_I(m, from)[3], &rx, &rn); uint64_t z, slot; uint32_t bind;
    if (XGS_OP(m, rt) != 59 || XGS_I(m, rt)[3] != 2 || rn != 2 || !xgs_const(m, rx[0], &z) || z || !xgs_const(m, rx[1], &slot) || slot > 30 || !xgs_deco(m, rt, 33, &bind) || bind != 640) return -1;
    return xgs_word(c, base, ix, n, at, slot);
}
// The node of one scalar of a value; -1 unknown, -2 (fragment stage) it is an input, whose place is in c->loc.
static int xgs_value(xgs_ctx *c, uint32_t id, xgs_path at)
{
    xgs_mod *m = c->m; const uint32_t op = XGS_OP(m, id); if (!op || c->deep > 60) return -1;
    const uint32_t *i = XGS_I(m, id), wc = XGS_N(m, id); xgs_path none = { { 0 }, 0 }; int r = -1, a, b; uint64_t k;
    c->deep++;
    switch (op) {
    case 43: case 46: if ((op == 46 || !at.n) && xgs_const(m, id, &k)) r = xgs_add(c, XGS_K, (uint8_t)(op == 43 && xgs_bits(m, i[1]) == 64 ? 64 : 32), 0, 0, k); break;
    case 44: case 80:   // a composite, by its parts
        if (!at.n) break;
        if (op == 80 && XGS_OP(m, i[1]) == 23) { uint32_t left = at.i[0]; for (uint32_t q = 3; q < wc; q++) { const uint32_t t = xgs_type(m, i[q]), nq = XGS_OP(m, t) == 23 ? XGS_I(m, t)[3] : 1; if (left < nq) { if (XGS_OP(m, t) == 23) { none.i[0] = left; none.n = 1; } r = xgs_value(c, i[q], none); break; } left -= nq; } break; }
        if (at.i[0] + 3 < wc) { for (int q = 1; q < at.n; q++) none.i[none.n++] = at.i[q]; r = xgs_value(c, i[3 + at.i[0]], none); } break;
    case 61: r = xgs_load(c, id, at); break;
    case 79: if (at.n == 1 && at.i[0] + 5 < wc) { const uint32_t t = xgs_type(m, i[3]), n1 = XGS_OP(m, t) == 23 ? XGS_I(m, t)[3] : 0, s = i[5 + at.i[0]]; if (!n1 || s == ~0u) break; none.n = 1; none.i[0] = s < n1 ? s : s - n1; r = xgs_value(c, s < n1 ? i[3] : i[4], none); } break;
    case 81: if (wc >= 5 && (int)wc - 4 + at.n <= 6) { for (uint32_t q = 4; q < wc; q++) none.i[none.n++] = i[q]; for (int q = 0; q < at.n; q++) none.i[none.n++] = at.i[q]; r = xgs_value(c, i[3], none); } break;
    case 82: if (wc >= 6) { const int nx = (int)wc - 5; int same = 1; if (nx > at.n) { for (int q = 0; q < at.n; q++) same &= i[5 + q] == at.i[q]; if (same) break; r = xgs_value(c, i[4], at); break; }
        for (int q = 0; q < nx; q++) same &= i[5 + q] == at.i[q]; if (!same) r = xgs_value(c, i[4], at); else { for (int q = nx; q < at.n; q++) none.i[none.n++] = at.i[q]; r = xgs_value(c, i[3], none); } } break;
    case 83: case 400: r = xgs_value(c, i[3], at); break;
    case 124: { const uint32_t t = xgs_type(m, i[3]), u = i[1]; const int v1 = XGS_OP(m, t) == 23, v2 = XGS_OP(m, u) == 23; const uint32_t b1 = xgs_bits(m, v1 ? XGS_I(m, t)[2] : t), b2 = xgs_bits(m, v2 ? XGS_I(m, u)[2] : u); if (v1 == v2 && b1 && b1 == b2) r = xgs_value(c, i[3], at); } break;
    case 113: case 114: if (!at.n && !c->asked) { const uint32_t f = xgs_bits(m, xgs_type(m, i[3])), t = xgs_bits(m, i[1]); a = xgs_value(c, i[3], none); if (a < 0 || !f || !t) break; if (op == 114 && t > f) a = xgs_add(c, XGS_SEXT, (uint8_t)f, a, 0, 0); r = xgs_add(c, XGS_CUT, (uint8_t)t, a, 0, 0); } break;
    case 128: case 130: case 132: case 194: case 196: case 197: case 199: if (at.n || c->asked || wc != 5) break;
        a = xgs_value(c, i[3], none); b = xgs_value(c, i[4], none); { const uint32_t t = xgs_bits(m, i[1]); if (t) r = xgs_add(c, op == 128 ? XGS_ADD : op == 130 ? XGS_SUB : op == 132 ? XGS_MUL : op == 194 ? XGS_SHR : op == 196 ? XGS_SHL : op == 197 ? XGS_OR : XGS_AND, (uint8_t)t, a, b, 0); } break;
    }
    c->deep--; return r;
}
// The one store into the output at a place (location * 4 + component); 0 when there is none, or more than one.
static uint32_t xgs_store(const xgs_mod *m, uint32_t loc, uint32_t *comps)
{
    uint32_t v = 0;
    for (size_t k = 5; k < m->n; k += m->w[k] >> 16) {
        if ((m->w[k] & 0xffffu) != 62 || (m->w[k] >> 16) < 3) continue;
        const uint32_t *ix = NULL; int n = 0; const uint32_t b = xgs_chain(m, m->w[k + 1], &ix, &n); uint32_t l = 0;
        if (XGS_OP(m, b) != 59 || XGS_I(m, b)[3] != 3 || xgs_deco(m, b, 11, NULL) || !xgs_deco(m, b, 30, &l) || l != loc) continue;
        if (v || n || xgs_deco(m, b, 31, NULL) || xgs_deco(m, b, 32, NULL) || !m->seq[k]) return 0;   // not whole, not always, or a second colour
        v = m->w[k + 2]; const uint32_t t = xgs_type(m, v); *comps = XGS_OP(m, t) == 23 ? XGS_I(m, t)[3] : 1;
    }
    return v;
}
static uint64_t xgs_cut(uint64_t v, unsigned bits) { return bits >= 64 ? v : v & ((1ull << bits) - 1); }
static int xgs_is_one(uint64_t v, unsigned bits) { return bits == 16 ? v >= 0x3c00 && v <= 0x7c00 : v >= 0x3f800000 && v <= 0x7f800000; }
static int xg_solid_plan(const void *vs, size_t vb, const void *fs, size_t fb, xgs_plan *p)
{
    xgs_mod f, v; int r = XGS_UNKNOWN; uint32_t n = 0; memset(p, 0, sizeof *p);
    if (!xgs_open(&f, (const uint32_t *)fs, fb / 4)) return r;
    if (f.images) { xgs_close(&f); return XGS_IMAGE; }
    const uint32_t out = xgs_store(&f, 0, &n); xgs_ctx c = { &f, p, ~0u, 1, 0 }; xgs_path a = { { 3 }, 1 };
    const int k = out && n == 4 ? xgs_value(&c, out, a) : -1;
    if (k >= 0) { if (p->v[k].op == XGS_K && xgs_is_one(p->v[k].k, 32) && p->v[k].bits == 32) r = XGS_OPAQUE; }
    else if (k == -2 && xgs_open(&v, (const uint32_t *)vs, vb / 4)) {
        memset(p, 0, sizeof *p); const uint32_t from = xgs_store(&v, c.loc / 4, &n); xgs_ctx d = { &v, p, 0, 0, 0 }; a.i[0] = c.loc % 4;
        const int q = from && a.i[0] < n && n > 1 ? xgs_value(&d, from, a) : -1;
        if (q >= 0 && (p->v[q].op == XGS_READ || p->v[q].op == XGS_K)) { p->out = (uint16_t)q; r = p->v[q].op == XGS_READ ? XGS_PLAN : xgs_is_one(p->v[q].k, 32) ? XGS_OPAQUE : XGS_UNKNOWN; }
        xgs_close(&v);
    }
    xgs_close(&f); return r;
}
// Is it opaque for this instance? rd copies n bytes at off of a buffer slot, or says 0.
static int xg_solid_opaque(const xgs_plan *p, uint32_t instance, int (*rd)(void *, unsigned, uint64_t, void *, unsigned), void *ctx)
{
    uint64_t v[64];
    for (int i = 0; i < p->n; i++) {
        const xgs_node *q = p->v + i; const uint64_t a = v[i ? q->a : 0], b = v[i ? q->b : 0]; uint64_t r = 0;
        switch (q->op) {
        case XGS_K: r = q->k; break; case XGS_INST: r = instance; break;
        case XGS_READ: if (!rd(ctx, (unsigned)q->k, a, &r, q->bits / 8)) return 0; break;
        case XGS_ADD: r = a + b; break; case XGS_SUB: r = a - b; break; case XGS_MUL: r = a * b; break; case XGS_AND: r = a & b; break; case XGS_OR: r = a | b; break;
        case XGS_SHL: r = b < 64 ? a << b : 0; break; case XGS_SHR: r = b < 64 ? a >> b : 0; break; case XGS_CUT: r = a; break;
        case XGS_SEXT: r = (uint64_t)((int64_t)(a << (64 - q->bits)) >> (64 - q->bits)); v[i] = r; continue;
        default: return 0; }
        v[i] = xgs_cut(r, q->bits);
    }
    return p->n && p->out < p->n && xgs_is_one(v[p->out], p->v[p->out].bits);
}
#endif
