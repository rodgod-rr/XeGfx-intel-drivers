// <wtl> What a shader's result really depends on, by binding number. Host-independent: tools/tests/test_spirv_live.c.
//
// Core Animation's fragment shaders load [[color(0)]] to [[color(2)]] and a texture first thing and, in most variants, never use
// them; Mesa drops such a load, but a module that DECLARES the binding looked like one that reads it. So each of an app's
// window fills paid for a copy of the whole window, a flush before every draw, and one draw per triangle.
//
// Backwards from everything that can be seen from outside (a store that is not to a function's own variable, an image write, an
// atomic, a branch's condition, a call's arguments): what those depend on is live. The order of stores to a variable is not
// looked at, so the answer can be "live" for something that is not, never the reverse. An instruction this does not know: no
// answer (0), and the caller takes every declared binding as read.
//
// A texture is mostly not read through its own binding but through the heap, by the handle in the address table (binding 640: 32
// buffer addresses, 32 addresses of the table itself, then one handle for each texture index). A live read of the table at
// a constant place is a read of that texture; anywhere else, or of the table's own address, of all of them.
#ifndef NVMTL_SPIRV_LIVE_H
#define NVMTL_SPIRV_LIVE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { NVMTL_SL_FAIL = 0, NVMTL_SL_NONE, NVMTL_SL_VALUE, NVMTL_SL_LEAF, NVMTL_SL_ROOT, NVMTL_SL_ROOT_VALUE, NVMTL_SL_STORE };
#define NVMTL_SL_TABLE 640
#define NVMTL_SL_TEX0 32      /* binding of texture 0 */
#define NVMTL_SL_NTEX 128
static int nvmtl_sl_kind(uint32_t op)
{
    if (op <= 8 && op != 1) return NVMTL_SL_NONE;                                   // names, source lines
    if (op == 1 || (op >= 41 && op <= 52 && op != 47) || op == 54 || op == 55 || op == 59) return NVMTL_SL_LEAF;   // undef, constants, functions, variables
    if (op == 10 || op == 11 || (op >= 14 && op <= 17) || (op >= 19 && op <= 39) || op == 56 || (op >= 71 && op <= 75) || op == 317 || (op >= 330 && op <= 332)
        || op == 5632 || op == 5633) return NVMTL_SL_NONE;                          // extensions, entry points, types, decorations
    if (op == 246 || op == 247 || op == 248 || op == 249 || op == 252 || op == 253 || op == 255 || op == 4416 || op == 5380 || op == 224 || op == 225) return NVMTL_SL_NONE;   // the conditions that lead here are roots
    if (op == 250 || op == 251 || op == 254 || op == 63 || op == 64 || op == 99 || op == 228) return NVMTL_SL_ROOT;   // conditions, returns, copies, image and atomic stores
    if (op == 57 || op == 227 || (op >= 229 && op <= 242)) return NVMTL_SL_ROOT_VALUE;    // calls and atomics: a result too
    if (op == 62) return NVMTL_SL_STORE;
    if (op == 12 || (op >= 60 && op <= 61) || (op >= 65 && op <= 68) || op == 70 || (op >= 77 && op <= 84) || (op >= 86 && op <= 98) || op == 100
        || (op >= 103 && op <= 107) || (op >= 109 && op <= 124) || (op >= 126 && op <= 152) || (op >= 154 && op <= 191) || (op >= 194 && op <= 205)
        || (op >= 207 && op <= 215) || op == 245 || (op >= 333 && op <= 366) || (op >= 400 && op <= 403)) return NVMTL_SL_VALUE;
    return NVMTL_SL_FAIL;
}
// pt: the table variable's pointer type. 1 when it points to a struct whose first member is an array of 8-byte elements.
static int nvmtl_sl_table_type(const uint32_t *w, size_t nw, uint32_t pt, const uint8_t *seen, uint32_t bound)
{
    uint32_t want = pt, op = 32;
    for (int step = 0; step < 2; step++) {
        uint32_t next = 0;
        for (size_t i = 5; i < nw; i += w[i] >> 16) if ((w[i] & 0xffffu) == op && (w[i] >> 16) >= (op == 32 ? 4u : 3u) && w[i + 1] == want) { next = op == 32 ? w[i + 3] : w[i + 2]; break; }
        if (!next) return 0;
        want = next; op = 30;
    }
    return want < bound && (seen[want] & 4);
}
#define NVMTL_LIVE_WORDS 10   /* bindings 0 to 639: buffers, textures, samplers, input attachments (192), storage images (480) */
// out: the bindings below 640 the result depends on, but for descriptor set `heap_set` (the bindless heap, whose numbers mean something else).
// 1 when known, 0 when not.
static int nvmtl_spirv_live(const void *code, size_t bytes, uint32_t heap_set, uint64_t out[NVMTL_LIVE_WORDS])
{
    const uint32_t *w = (const uint32_t *)code; const size_t nw = bytes / 4;
    memset(out, 0, 8 * NVMTL_LIVE_WORDS);
    if (!code || bytes % 4 || nw < 5 || w[0] != 0x07230203u) return 0;
    const uint32_t bound = w[3]; if (!bound || bound > (1u << 22) || nw > (1u << 28)) return 0;
    // def: the instruction that makes an id; store: the last store to it, and next[] by instruction would need as many again, so the
    // stores to a function's variables are chained through a list of their own
    uint32_t *def = (uint32_t *)calloc(bound, 4), *head = (uint32_t *)calloc(bound, 4), *stack = (uint32_t *)malloc((size_t)bound * 4);
    uint8_t *seen = (uint8_t *)calloc(bound, 1);
    size_t nst = 0; int ok = 0, all = 0; uint32_t *st = NULL, sp = 0;
    if (!def || !head || !stack || !seen) goto done;   // seen: bit 0 live, bit 1 the address table, bit 2 an array of 8-byte elements
    for (size_t i = 5, n; i < nw; i += n) {
        n = w[i] >> 16; if (!n || i + n > nw) goto done;
        if ((w[i] & 0xffffu) != 71 || n != 4 || w[i + 1] >= bound) continue;
        if (w[i + 2] == 33 && w[i + 3] == NVMTL_SL_TABLE) seen[w[i + 1]] |= 2;
        if (w[i + 2] == 6 && w[i + 3] == 8) seen[w[i + 1]] |= 4;
    }
    for (size_t i = 5, n; i < nw; i += n) {
        n = w[i] >> 16; const uint32_t op = w[i] & 0xffffu; if (!n || i + n > nw) goto done;
        const int k = nvmtl_sl_kind(op); if (k == NVMTL_SL_FAIL) goto done;
        if (k == NVMTL_SL_VALUE || k == NVMTL_SL_LEAF || k == NVMTL_SL_ROOT_VALUE) { if (n < 3 || w[i + 2] >= bound || def[w[i + 2]]) goto done; def[w[i + 2]] = (uint32_t)i; }
        if (k == NVMTL_SL_STORE) { if (n < 3) goto done; nst++; }
    }
    st = (uint32_t *)malloc((nst + 1) * 8); if (!st) goto done;
#define NVMTL_SL_MARK(id) do { const uint32_t id_ = (id); if (id_ < bound && !(seen[id_] & 1)) { seen[id_] |= 1; stack[sp++] = id_; } } while (0)
    nst = 1;
    for (size_t i = 5, n; i < nw; i += n) {
        n = w[i] >> 16; const uint32_t op = w[i] & 0xffffu; const int k = nvmtl_sl_kind(op);
        if (k == NVMTL_SL_STORE) {
            const uint32_t to = w[i + 1], d = to < bound ? def[to] : 0;
            if (d && (w[d] & 0xffffu) == 59 && (w[d] >> 16) >= 4 && w[d + 3] == 7) { st[2 * nst] = w[i + 2]; st[2 * nst + 1] = head[to]; head[to] = (uint32_t)nst++; }   // seen only if the variable is
            else { NVMTL_SL_MARK(to); NVMTL_SL_MARK(w[i + 2]); }
        } else if (k == NVMTL_SL_ROOT || k == NVMTL_SL_ROOT_VALUE) for (size_t a = k == NVMTL_SL_ROOT ? 1 : 3; a < n; a++) NVMTL_SL_MARK(w[i + a]);
        else if (op == 12 && n > 4 && (w[i + 4] == 35 || w[i + 4] == 51)) for (size_t a = 5; a < n; a++) NVMTL_SL_MARK(w[i + a]);   // Modf, Frexp: they store through a pointer
    }
    while (sp) {
        const uint32_t id = stack[--sp];
        for (uint32_t s = head[id]; s; s = st[2 * s + 1]) NVMTL_SL_MARK(st[2 * s]);
        const uint32_t d = def[id]; if (!d || nvmtl_sl_kind(w[d] & 0xffffu) != NVMTL_SL_VALUE) continue;
        const uint32_t dop = w[d] & 0xffffu, dn = w[d] >> 16;
        if ((dop == 65 || dop == 66) && dn >= 6 && w[d + 3] < bound && (seen[w[d + 3]] & 2)) {   // table[0][place]
            const uint32_t k = w[d + 5] < bound ? def[w[d + 5]] : 0, v = def[w[d + 3]];
            const uint32_t place = k && (w[k] & 0xffffu) == 43 && (w[k] >> 16) == 4 ? w[k + 3] : UINT32_MAX;
            if (!v || !nvmtl_sl_table_type(w, nw, w[v + 1], seen, bound) || (place >= 32 && place < 64) || place >= 64 + NVMTL_SL_NTEX) all = 1;
            else if (place >= 64) out[(NVMTL_SL_TEX0 + place - 64) >> 6] |= 1ull << ((NVMTL_SL_TEX0 + place - 64) & 63);
        } else for (uint32_t a = 3; a < dn; a++) if (w[d + a] < bound && (seen[w[d + a]] & 2)) all = 1;   // the table used some other way
        for (uint32_t a = 3; a < dn; a++) NVMTL_SL_MARK(w[d + a]);   // literal operands may mark an id by chance: more live, never less
    }
#undef NVMTL_SL_MARK
    for (size_t i = 5; i < nw; i += w[i] >> 16)
        if ((w[i] & 0xffffu) == 71 && (w[i] >> 16) == 4 && w[i + 2] == 34 && w[i + 3] == heap_set && w[i + 1] < bound) seen[w[i + 1]] &= ~1u;
    for (size_t i = 5; i < nw; i += w[i] >> 16)
        if ((w[i] & 0xffffu) == 71 && (w[i] >> 16) == 4 && w[i + 2] == 33 && w[i + 1] < bound && (seen[w[i + 1]] & 1) && w[i + 3] < 64 * NVMTL_LIVE_WORDS) out[w[i + 3] >> 6] |= 1ull << (w[i + 3] & 63);
    if (all) for (uint32_t b = NVMTL_SL_TEX0; b < NVMTL_SL_TEX0 + NVMTL_SL_NTEX; b++) out[b >> 6] |= 1ull << (b & 63);
    ok = 1;
done:
    free(def); free(head); free(stack); free(seen); free(st);
    if (!ok) memset(out, 0, 8 * NVMTL_LIVE_WORDS);
    return ok;
}
#endif
