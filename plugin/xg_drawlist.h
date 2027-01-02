// xg_drawlist.h - what each draw of a large pass of WindowServer paints, for measuring only (<wtl>). Included by NVMTLObjects.m.
//
// A UHD spends its time on a 3840x2160 screen by the pixel, and the list tells which pixels are painted again by a later opaque draw. One line for a pass
// (P) and one for each draw (D): pixel shader, blending, textures, scissor and the rectangles, in pixels of the target. Nothing is changed in any draw.
// 16777216 in xe-live's second number, which only root can write, for WindowServer: the passes that begin in 50 ms of
// every 250, 120000 lines at most each time it is turned on, and one file.
// NVMTL_DRAWLIST=1 is the same for one process.
#define XG_DL_BIT 16777216u
#define XG_DL_LINES 120000
#define XG_DL_RECTS 40
@interface NVMTLRenderCommandEncoder () { @public uint32_t _dlPass; uint8_t _dlOn; } @end
static pthread_mutex_t g_dl_lock = PTHREAD_MUTEX_INITIALIZER; static FILE *g_dl_file; static int g_dl_left; static uint32_t g_dl_pass;
static int nvmtl_dl_armed(void) {
    static int ws = -1, env; static _Atomic int was;
    if (ws < 0) { const char *e = getenv("NVMTL_DRAWLIST"), *pn = getprogname(); env = e && *e == '1'; ws = pn && !strcmp(pn, "WindowServer"); }
    const int on = env || (ws && (nvmtl_xe_opt() & XG_DL_BIT) != 0);
    if (on && !atomic_exchange(&was, 1)) { pthread_mutex_lock(&g_dl_lock); g_dl_left = XG_DL_LINES; pthread_mutex_unlock(&g_dl_lock); }
    else if (!on && atomic_load(&was)) atomic_store(&was, 0);
    return on && (env || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 50000000ull % 5 == 0);
}
static void nvmtl_dl_line(const char *s) {
    pthread_mutex_lock(&g_dl_lock);
    if (g_dl_left > 0) {
        if (!g_dl_file) { char p[512]; const char *td = getenv("TMPDIR"); snprintf(p, sizeof p, "%s/nvmtl-drawlist-%d.log", td && *td ? td : "/tmp", (int)getpid());
            const int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW, 0600); g_dl_file = fd >= 0 ? fdopen(fd, "a") : NULL; if (!g_dl_file) { if (fd >= 0) close(fd); g_dl_left = 0; } }
        if (g_dl_file) { fputs(s, g_dl_file); if (!--g_dl_left) fputs("FIM\n", g_dl_file); if (!(g_dl_left & 63)) fflush(g_dl_file); }
    }
    pthread_mutex_unlock(&g_dl_lock);
}
static uint32_t nvmtl_dl_hash(NVMTLRenderPipelineState *p) {   // the number nvmtl_vk_pt_note gives the same shader
    static const char key = 0; NSNumber *n = objc_getAssociatedObject(p, &key); if (n) return n.unsignedIntValue;
    uint32_t h = 2166136261u; NVMTLFunction *f = (NVMTLFunction *)p->_descriptor.fragmentFunction; NSData *d = [f isKindOfClass:[NVMTLFunction class]] ? f->_spirv : nil; const uint8_t *b = d.bytes;
    for (NSUInteger i = 0; i < d.length; i++) { h ^= b[i]; h *= 16777619u; }
    objc_setAssociatedObject(p, &key, @(h), OBJC_ASSOCIATION_RETAIN_NONATOMIC); return h;
}
static void nvmtl_dl_draw(NVMTLRenderCommandEncoder *e, NVMTLBuffer *ib, NSUInteger off, NSUInteger count, BOOL is32, NSInteger base, NSUInteger inst, MTLPrimitiveType type) {
    if (!e->_dlOn) e->_dlOn = (uint64_t)e->_pass.w * e->_pass.h >= 300000 && nvmtl_dl_armed() ? 2 : 1;
    if (e->_dlOn != 2 || !e->_ps) return;
    char s[2400]; int n = 0; const size_t N = sizeof s - 64;
#define DL(...) do { if (n < (int)N) { n += snprintf(s + n, N - (size_t)n, __VA_ARGS__); if (n > (int)N) n = (int)N; } } while (0)
    if (!e->_dlPass) { pthread_mutex_lock(&g_dl_lock); e->_dlPass = ++g_dl_pass; pthread_mutex_unlock(&g_dl_lock); NVMTLTexture *t = e->_target ? (e->_target->_parent ?: e->_target) : nil;
        DL("P %u %.3f %ux%u load %u alvo %p%s\n", e->_dlPass, (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e6, e->_pass.w, e->_pass.h, e->_load, (__bridge void *)t, t && t->_surf ? " surf" : ""); nvmtl_dl_line(s); n = 0; }
    MTLRenderPipelineColorAttachmentDescriptor *c = e->_ps->_descriptor.colorAttachments[0]; const uint8_t k = nvmtl_cov_pipeline(e->_ps);
    DL("D %u %08x %s k%u b%d %lu %lu %lu m%lx t%lu n%lu i%lu", e->_dlPass, nvmtl_dl_hash(e->_ps), e->_ps->_vname.UTF8String ?: "-", k, c.blendingEnabled, (unsigned long)c.sourceRGBBlendFactor, (unsigned long)c.destinationRGBBlendFactor, (unsigned long)c.rgbBlendOperation, (unsigned long)c.writeMask, (unsigned long)type, (unsigned long)count, (unsigned long)inst);
    if (e->_cb->_c.self_tex || e->_cb->_c.fetch_draw || e->_cb->_c.semu_layout) DL(" le%d%d%d", e->_cb->_c.self_tex != 0, e->_cb->_c.fetch_draw != 0, e->_cb->_c.semu_layout != NULL);   // reads what is already painted
    if (e->_hasSC) DL(" sc %u,%u,%u,%u", e->_sc[0], e->_sc[1], e->_sc[2], e->_sc[3]);
    for (int i = 0; i < NVMTL_DUP_TEX; i++) if (e->_dupTex[i]) { NVMTLTexture *t = e->_dupTex[i], *r = t->_parent ?: t; nvk_image *im = [t nvi]; if (im && im->w > 64) DL(" tx%d %ux%u f%u%s %p", i, im->w, im->h, (unsigned)t->_fmt, r->_surf ? "s" : "", (__bridge void *)r); }
    // the rectangles, as the vertices are now: Core Animation has written them by the time it draws (xg_srcdraw.h)
    NVMTLBuffer *vb = e->_vbufAt[1], *mb = e->_vbufAt[2]; MTLVertexDescriptor *vd = e->_ps->_descriptor.vertexDescriptor; MTLVertexAttributeDescriptor *a0 = vd.attributes[0];
    const uint8_t *ip = ib && !(ib->_ropt & MTLResourceStorageModePrivate) ? [ib contents] : NULL, *vp = vb && !(vb->_ropt & MTLResourceStorageModePrivate) ? [vb contents] : NULL, *mp = mb && !(mb->_ropt & MTLResourceStorageModePrivate) ? [mb contents] : NULL;
    const NSUInteger st = vd.layouts[1].stride, vo = e->_vbufOff[1] + a0.offset, mo = e->_vbufOff[2], is = is32 ? 4 : 2;
    if (type == MTLPrimitiveTypeTriangle && a0.format == MTLVertexFormatFloat4 && a0.bufferIndex == 1 && st >= 16 && !((e->_vstrideSet >> 1) & 1) && vp && mp && (!ib || (ip && off + count * is <= ib->_b.size)) && vo < vb->_b.size && mo + 64 <= mb->_b.size) {
        float m[16]; memcpy(m, mp + mo, 64); const float vx = e->_hasVP ? e->_vp[0] : 0, vy = e->_hasVP ? e->_vp[1] : 0, vw = e->_hasVP ? e->_vp[2] : e->_pass.w, vh = e->_hasVP ? e->_vp[3] : e->_pass.h; NSUInteger q = 0;
        for (NSUInteger i = 0; i + 3 <= count && q < XG_DL_RECTS; q++) {
            float p[6][2]; int ok = 1; const int want = i + 6 <= count ? 6 : 3;
            for (int j = 0; j < want && ok; j++) { uint32_t x = (uint32_t)(i + (NSUInteger)j); if (ib) { if (is32) memcpy(&x, ip + off + 4 * (i + (NSUInteger)j), 4); else { uint16_t u; memcpy(&u, ip + off + 2 * (i + (NSUInteger)j), 2); x = u; } }
                const int64_t v = (int64_t)x + base; float a[4], r[4]; if (v < 0 || (uint64_t)v * st + 16 > vb->_b.size - vo) { ok = 0; break; }
                memcpy(a, vp + vo + (size_t)v * st, 16); for (int z = 0; z < 4; z++) r[z] = m[z] * a[0] + m[4 + z] * a[1] + m[8 + z] * a[2] + m[12 + z] * a[3];
                if (!(r[3] > 1e-4f)) { ok = 0; break; }
                p[j][0] = vx + (r[0] / r[3] + 1.0f) * 0.5f * vw; p[j][1] = vy + (1.0f - r[1] / r[3]) * 0.5f * vh; }
            if (!ok) { DL(" ?"); break; }
            float b[4] = { p[0][0], p[0][1], p[0][0], p[0][1] }; double area = 0;
            for (int j = 1; j < want; j++) { b[0] = fminf(b[0], p[j][0]); b[1] = fminf(b[1], p[j][1]); b[2] = fmaxf(b[2], p[j][0]); b[3] = fmaxf(b[3], p[j][1]); }
            for (int t = 0; t < want / 3; t++) { const float *A = p[3 * t], *B = p[3 * t + 1], *C = p[3 * t + 2]; area += fabs(((double)B[0] - A[0]) * ((double)C[1] - A[1]) - ((double)C[0] - A[0]) * ((double)B[1] - A[1])) / 2; }
            const double box = ((double)b[2] - b[0]) * ((double)b[3] - b[1]); int corners = want == 6;
            for (int j = 0; j < want && corners; j++) corners = (fabsf(p[j][0] - b[0]) < .02f || fabsf(p[j][0] - b[2]) < .02f) && (fabsf(p[j][1] - b[1]) < .02f || fabsf(p[j][1] - b[3]) < .02f);
            if (corners && fabs(area - box) < 1e-3 * box + .1) DL(" R%.2f,%.2f,%.2f,%.2f", b[0], b[1], b[2], b[3]);   // two triangles that make a rectangle
            else DL(" T%.2f,%.2f,%.2f,%.2f,%.0f", b[0], b[1], b[2], b[3], area);
            i += (NSUInteger)want;
        }
        if (q >= XG_DL_RECTS) DL(" mais");
    } else DL(" sem-vertices");
#undef DL
    s[n++] = '\n'; s[n] = 0; nvmtl_dl_line(s);
}
