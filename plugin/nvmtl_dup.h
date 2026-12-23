// <wtl> Repeated passes (diagnosis only, while a passtime request is being served): gives every render pass a number made of what
// it draws, so that the profile can tell how much GPU time goes into images that an earlier pass had already made.
// The number of a pass covers its size and clear colour, and for each draw the pipeline, the viewport and scissor, the vertices its
// indices name, the constants bound and the content numbers of the textures it reads. The texture it wrote then carries the number
// of the pass. A texture written in any other way gets a number of its own, a surface its id and seed. Vertices may change until the
// commit, so draws are only noted while recording and read right before the submission. Two numbers per pass: constants are read
// 64 bytes long in the first and 256 in the second (their real size is not known here): the first can take different draws for
// equal, the second equal ones for different; the truth lies between the two. Of a vertex only the words of its attributes count:
// Core Animation leaves whatever was in memory in the rest, and in attribute 2, its second texture coordinate, when nothing reads it:
// the first number never looks at that one, the second only in a draw with a texture. Nor does the first count what the target held
// before a pass that loads it: Core Animation loads targets that it then paints whole.
struct nvmtl_dup { unsigned n, cap; nvmtl_dup_rec *r; };
static pthread_mutex_t g_dup_lock = PTHREAD_MUTEX_INITIALIZER; static uint64_t g_dup_uid; static uint32_t g_dup_ep = 1;
int nvmtl_dup_on(void) { return __atomic_load_n(&g_pt_left, __ATOMIC_RELAXED) > 0; }
nvmtl_dup_rec *nvmtl_dup_add(nvk_cmdbuf *c, int kind)
{
    if (!c || !nvmtl_dup_on()) return NULL;
    struct nvmtl_dup *d = c->dup; if (!d) { d = c->dup = calloc(1, sizeof *d); if (!d) return NULL; }
    if (d->n == d->cap) { const unsigned k = d->cap ? d->cap * 2 : 256; void *r = realloc(d->r, k * sizeof *d->r); if (!r) return NULL; d->r = r; d->cap = k; }
    nvmtl_dup_rec *r = &d->r[d->n++]; memset(r, 0, sizeof *r); r->kind = (uint8_t)kind; r->pass = (uint16_t)c->pt_n; return r;
}
uint64_t nvmtl_dup_mix(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = p; uint64_t w;
    for (; n >= 8; n -= 8, b += 8) { memcpy(&w, b, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    if (n) { w = 0; memcpy(&w, b, n); h = (h ^ w ^ n) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    return h;
}
static void nvmtl_dup_set(nvk_image *i, uint64_t a, uint64_t b) { i->cid[0] = a; i->cid[1] = b; i->cid_ep = g_dup_ep; i->cid_seed = i->cid_surf ? IOSurfaceGetSeed((IOSurfaceRef)i->cid_surf) : 0; }
static void nvmtl_dup_get(nvk_image *i, uint64_t o[2])
{
    if (i->cid_ep == g_dup_ep && (!i->cid_surf || i->cid_seed == IOSurfaceGetSeed((IOSurfaceRef)i->cid_surf))) { o[0] = i->cid[0]; o[1] = i->cid[1]; return; }
    if (i->cid_surf) { const uint32_t k[2] = { IOSurfaceGetID((IOSurfaceRef)i->cid_surf), IOSurfaceGetSeed((IOSurfaceRef)i->cid_surf) }; o[0] = o[1] = nvmtl_dup_mix(77, k, 8); return; }
    const uint64_t u = ++g_dup_uid; o[0] = o[1] = nvmtl_dup_mix(99, &u, 8); nvmtl_dup_set(i, o[0], o[1]);
}
void nvmtl_dup_forget(nvk_image *i) { if (i) i->cid_ep = 0; }   // written outside a command buffer
static void nvmtl_dup_resolve(nvk_cmdbuf *c)   // right before the submission
{
    struct nvmtl_dup *d = c->dup; if (!d) return;
    static int was; pthread_mutex_lock(&g_dup_lock);
    for (unsigned i = 0; i < d->n; i++) {
        nvmtl_dup_rec *r = &d->r[i]; uint64_t t[2];
        if (r->kind == NVMTL_DUP_WRITE) {   // a copy keeps what it copies; anything else is new content
            if (!r->dst) continue;
            if (r->tex[0]) { uint64_t o[2]; nvmtl_dup_get(r->tex[0], t); nvmtl_dup_get(r->dst, o);
                for (int k = 0; k < 2; k++) t[k] = nvmtl_dup_mix(nvmtl_dup_mix(t[k], &r->key, 8), r->whole ? "" : (const char *)&o[k], r->whole ? 0 : 8); nvmtl_dup_set(r->dst, t[0], t[1]); }
            else if (r->key) nvmtl_dup_set(r->dst, r->key, r->key);
            else r->dst->cid_ep = 0;
            continue; }
        if (r->kind != NVMTL_DUP_PASS || !r->dst) continue;
        uint64_t h[2] = { r->key, r->key }; unsigned j = i + 1;
        if (r->count) { nvmtl_dup_get(r->dst, t); h[1] = nvmtl_dup_mix(h[1], &t[1], 8); }   // loads what was there
        for (; j < d->n && d->r[j].kind == NVMTL_DUP_DRAW; j++) {
            const nvmtl_dup_rec *q = &d->r[j];
            for (int k = 0; k < 2; k++) h[k] = nvmtl_dup_mix(h[k], &q->key, 8);
            for (int s = 0; s < NVMTL_DUP_TEX; s++) if (q->tex[s]) { nvmtl_dup_get(q->tex[s], t); for (int k = 0; k < 2; k++) h[k] = nvmtl_dup_mix(h[k], &t[k], 8); }
            for (int s = 0; s < NVMTL_DUP_SPAN; s++) if (q->sp[s]) for (int k = 0; k < 2; k++) h[k] = nvmtl_dup_mix(h[k] + (uint64_t)s, q->sp[s], q->sn[s] < (k ? 256u : 64u) ? q->sn[s] : (k ? 256u : 64u));
            if (q->vtx) for (uint32_t v = 0; v < q->count && v < 4096; v++) {
                uint32_t x = v; if (q->idx) { if (q->is32) memcpy(&x, q->idx + 4 * v, 4); else { uint16_t y; memcpy(&y, q->idx + 2 * v, 2); x = y; } }
                const uint64_t at = ((uint64_t)x + (uint64_t)(int64_t)q->base) * q->stride; if (at + q->stride > q->vmax) continue;
                for (uint32_t w = 0; w < q->stride / 4 && w < 64; w++) for (int k = 0; k < 2; k++) if (q->vmask[k] >> w & 1) h[k] = nvmtl_dup_mix(h[k], q->vtx + at + 4 * w, 4); }
        }
        nvmtl_dup_set(r->dst, h[0], h[1]); if (r->pass < 128) { c->pt_id[r->pass][0] = h[0]; c->pt_id[r->pass][1] = h[1]; }
        i = j - 1;
    }
    const int on = nvmtl_dup_on(); if (was && !on) g_dup_ep++;   // writes are not followed while nothing is asked for: nothing known survives the gap
    was = on; pthread_mutex_unlock(&g_dup_lock);
}
static void nvmtl_dup_release(nvk_cmdbuf *c) { struct nvmtl_dup *d = c->dup; if (d) { c->dup = NULL; free(d->r); free(d); } }
void nvmtl_dup_write(nvk_cmdbuf *c, nvk_image *dst, nvk_image *src, uint64_t key, int whole)
{ nvmtl_dup_rec *r = dst ? nvmtl_dup_add(c, NVMTL_DUP_WRITE) : NULL; if (r) { r->dst = dst; r->tex[0] = src; r->key = key; r->whole = (uint8_t)whole; } }
void nvmtl_dup_pass(nvk_cmdbuf *c, const nvk_pass *ps)
{
    nvmtl_dup_rec *r = nvmtl_dup_add(c, NVMTL_DUP_PASS); if (!r) return;
    const uint32_t k[4] = { ps->w, ps->h, ps->colfmt[0], ps->load & NVMTL_LOAD_COLOUR(0) }; memset(c->pt_id[c->pt_n], 0, sizeof c->pt_id[0]);
    r->dst = ps->col[0]; r->count = k[3] != 0; r->key = nvmtl_dup_mix(nvmtl_dup_mix(1, k, sizeof k), ps->clear[0], r->count ? 0 : 16);
}
// </wtl>
