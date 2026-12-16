#!/usr/bin/env python3
# Prova, sem GPU, que o cache de conjuntos de descritores nunca liga um desenho ao recurso errado.
# Tira do plugin/nvmtl_vk.c as funcoes de producao (do cache ate nvmtl_snapshot_set_c), liga a um Vulkan de mentira que guarda
# o que cada conjunto contem e compara com a tabela de ligacoes depois de cada desenho, em sequencias aleatorias.
#   python3 -I g15/medir/teste_descritores.py [nvmtl_vk.c]     controles: -DSEM_COMPARA e -DSEM_LASTW tem de FALHAR
import os, re, subprocess, sys, tempfile
raiz = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
fonte = open(sys.argv[1] if len(sys.argv) > 1 else raiz + '/plugin/nvmtl_vk.c').read()
def entre(a, b):
    i = fonte.index(a); return fonte[i:fonte.index(b, i)]
tipos = entre('typedef struct { nvmtl_slot s[2][NVMTL_NBIND];', 'static VkDescriptorSetLayout g_setLayout;')
corpo = entre('#define NVMTL_E78_HAS(m, i)', '\nint nvmtl_vk_bind_buffer(nvk_cmdbuf *c')
# fica so a parte que decide e escreve; a alocacao do conjunto vira um contador
i = corpo.index('    VkDescriptorSet set = VK_NULL_HANDLE; VkDescriptorPool pool'); j = corpo.index('    c->sets[c->nsets++] = (nvk_setref){ pool, set };')
corpo = corpo[:i] + '    VkDescriptorSet set = novo_conjunto(c); void *pool = 0;\n' + corpo[j:]
C = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NVMTL_NBUF 32
#define NVMTL_NTEX 128
#define NVMTL_NSAMP 32
#define NVMTL_ADDRESS_BINDING 192
#define NVMTL_NSTEX 128
#define NVMTL_STEX_BASE 193
#define NVMTL_NBIND 321
#define NVMTL_BINDING_NUMBER(i) (i)
#define NVMTL_SSBO_ALIGN 16
#define NVMTL_TABLES_PER_PAGE 256
typedef struct O *VkDescriptorSet, *VkBuffer, *VkImageView, *VkSampler, *VkBufferView;
#define VK_NULL_HANDLE 0
#define VK_WHOLE_SIZE (~0ull)
typedef enum { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLER,
  VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE } VkDescriptorType;
enum { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL };
typedef struct { VkBuffer b; uint64_t o, r; } VkDescriptorBufferInfo;
typedef struct { VkSampler s; VkImageView v; int l; } VkDescriptorImageInfo;
typedef struct { int t; void *n; VkDescriptorSet dstSet; uint32_t b, e, c; VkDescriptorType ty; const VkDescriptorImageInfo *pi; const VkDescriptorBufferInfo *pb; const VkBufferView *pv; } VkWriteDescriptorSet;
typedef struct { int t; void *n; VkDescriptorSet src; uint32_t sb, se; VkDescriptorSet dst; uint32_t db, de, c; } VkCopyDescriptorSet;
#define buffer b
#define offset o
enum { NVMTL_SLOT_NONE = 0, NVMTL_SLOT_BUF, NVMTL_SLOT_TEX, NVMTL_SLOT_SAMP, NVMTL_SLOT_TEXBUF };
typedef struct { uint8_t kind; void *h; size_t off; size_t size; uint64_t address; } nvmtl_slot;
typedef struct { void *pool; void *set; } nvk_setref;
typedef struct { void *buf, *map, *view; } nvk_buffer; typedef nvk_buffer nvk_image;
typedef struct pg { nvk_buffer buffer_; struct pg *next; uint64_t *m; } nvmtl_address_page;
typedef struct { void *table; nvk_setref *sets; unsigned nsets, skipped; void *address_pages; unsigned address_count; uint32_t dyn_out[2]; void *tab_out[2]; } nvk_cmdbuf;
typedef struct { int bmask_ok, gmask_ok, tbany; uint64_t bmask[4], gmask[2][4], tbm[2][4]; uint32_t stex_hi[2]; } nvk_pipeline;
static nvk_buffer g_dummyBuf = { (void *)0x20000, 0, 0 }; static nvk_image g_dummyImg = { 0, 0, (void *)0x20008 }, g_dummyStex = { 0, 0, (void *)0x20010 };
static VkSampler g_dummySampler = (void *)0x20018; static VkBufferView g_dummyTexView = (void *)0x20020; static void *g_dev; static int g_mutable = 1;
#define nvlog(...) ((void)0)
enum { NVMTL_E78_H3 = 1, E78C_SETNEW, E78C_SETREUSE, E78C_WRITES, E78C_SETCACHE, E78C_N }; static unsigned long long K[8];
static int nvmtl_enc78_on(int r) { return 1; } static void nvmtl_enc78_count(int k, uint64_t n) { K[k] += n; }
static int nvmtl_table_ubo(void) { return 1; }
static VkDescriptorType binding_type(uint32_t i) { return i < 32 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : i < 160 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : i < 192 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; }
typedef struct { uint64_t h, o; } D; struct O { D d[NVMTL_NBIND]; };
static VkDescriptorSet novo_conjunto(nvk_cmdbuf *c) { c->sets = realloc(c->sets, (c->nsets + 1) * sizeof *c->sets); return calloc(1, sizeof(struct O)); }
static void pvkUpdateDescriptorSets(void *d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t nc, const VkCopyDescriptorSet *c) {
  for (uint32_t i = 0; i < n; i++) { D *x = &w[i].dstSet->d[w[i].b]; if (w[i].pb) *x = (D){ (uint64_t)w[i].pb->b, w[i].pb->o }; else if (w[i].pv) *x = (D){ (uint64_t)*w[i].pv, 0 }; else *x = (D){ (uint64_t)(w[i].pi->s ? (void *)w[i].pi->s : (void *)w[i].pi->v), 0 }; }
  for (uint32_t i = 0; i < nc; i++) c[i].dst->d[c[i].db] = c[i].src->d[c[i].sb]; }
static const nvmtl_slot *nvmtl_slot_checked(const nvmtl_slot *s, uint32_t w, uint32_t b) { return s; }
#undef buffer
#undef offset
#define TAB 32
#define NVMTL_EMB_KEYMAX 480
static int nvmtl_dirty_only_on(void) { return 1; }
static VkDescriptorSet nvmtl_snapshot_set_t(nvk_cmdbuf *c, uint32_t w, uint32_t hi, const uint64_t *tb) { abort(); }
''' + tipos + r'''
static int nvmtl_address_snapshot(nvk_cmdbuf *c, uint32_t which, VkDescriptorBufferInfo *out) {
  unsigned s = c->address_count % NVMTL_TABLES_PER_PAGE; nvmtl_address_page *p = c->address_pages;
  if (!s) { p = calloc(1, sizeof *p); p->m = calloc(NVMTL_TABLES_PER_PAGE * TAB, 8); p->buffer_.buf = p; p->next = c->address_pages; c->address_pages = p; }
  nvmtl_bindtable *t = c->table; for (int i = 0; i < TAB; i++) p->m[s * TAB + i] = t->s[which][i].kind == NVMTL_SLOT_BUF ? t->s[which][i].address + t->s[which][i].off : 0;
  *out = (VkDescriptorBufferInfo){ (void *)p, s, 1 }; c->address_count++; return 0; }
#define buffer_buf buffer_.buf
''' + corpo.replace('page->buffer.buf', 'page->buffer_.buf').replace('addressInfo.offset', 'addressInfo.o').replace('addressInfo.buffer', 'addressInfo.b').replace('ai.offset', 'ai.o') + r'''
static unsigned R(unsigned n) { static uint64_t x = 88172645463325252ull; x ^= x << 13; x ^= x >> 7; x ^= x << 17; return (unsigned)(x >> 20) % n; }
static void liga(nvmtl_bindtable *t, int w, uint32_t i, int kind, uint64_t h, size_t off) { nvmtl_slot *s = &t->s[w][i]; if (s->kind != kind || s->h != (void *)h || s->off != off) { t->dirty[w] = 1; t->chg[w][i >> 6] |= 1ull << (i & 63); }
  s->kind = kind; s->h = (void *)h; s->off = off; if (kind == NVMTL_SLOT_BUF) s->address = h << 8; }
#define N_PIPE 6
int main(void) {
  unsigned long erros = 0, desenhos = 0, e_tab = 0, e_buf = 0;
  for (int volta = 0; volta < 3000; volta++) {
    nvk_cmdbuf c = { 0 }; c.table = calloc(1, sizeof(nvmtl_bindtable)); nvmtl_bindtable *t = c.table; nvk_pipeline p[N_PIPE] = { 0 };
    for (int k = 0; k < N_PIPE; k++) { p[k].gmask_ok = 1; for (int w = 0; w < 2; w++) { if (!R(3)) for (int b = 0; b < 3; b++) p[k].gmask[w][0] |= 1ull << R(6);
        for (int b = 0; b < 3; b++) p[k].gmask[w][0] |= 1ull << (32 + R(4)); p[k].gmask[w][2] |= 1ull << (32 + R(3)); if (R(5)) p[k].gmask[w][3] |= 1; if (!R(4)) p[k].stex_hi[w] = 1 + R(2);
        if (!R(5)) { p[k].tbany = 1; p[k].tbm[w][0] |= 1ull << R(3); } } }
    for (int d = 0; d < 120; d++) {
      for (int w = 0; w < 2; w++) for (int m = R(4); m--;) switch (R(5)) {
        case 0: case 1: liga(t, w, R(6), NVMTL_SLOT_BUF, 0x100000 + 8 * R(3), 16 * R(4)); break;
        case 2: liga(t, w, 32 + R(4), R(6) ? NVMTL_SLOT_TEX : NVMTL_SLOT_TEXBUF, 0x200000 + 8 * R(3), 0); break;
        case 3: liga(t, w, 160 + R(3), NVMTL_SLOT_SAMP, 0x300000 + 8 * R(2), 0); break;
        case 4: liga(t, w, 193 + R(2), NVMTL_SLOT_TEX, 0x400000 + 8 * R(3), 0); break; }
      nvk_pipeline *q = &p[R(N_PIPE)]; desenhos++;
      for (int w = 0; w < 2; w++) { VkDescriptorSet s = nvmtl_snapshot_set_c(&c, w, q); static const uint64_t z[4]; const uint64_t *tb = q->tbany ? q->tbm[w] : z;
        for (uint32_t i = 0; i < 193 + q->stex_hi[w]; i++) { if (i < 193 && !NVMTL_E78_HAS(q->gmask[w], i)) continue; const nvmtl_slot *b = &t->s[w][i]; uint64_t h = 0, o = 0;
          if (i == 192) { nvmtl_address_page *g = (void *)s->d[i].h; int ruim = !g; for (int k = 0; !ruim && k < TAB; k++) ruim = g->m[c.dyn_out[w] * TAB + k] != (t->s[w][k].kind == NVMTL_SLOT_BUF ? t->s[w][k].address + t->s[w][k].off : 0); erros += ruim; e_tab += ruim; continue; }
          if (i < 32) { h = b->kind == NVMTL_SLOT_BUF ? (uint64_t)b->h : 0x20000; o = b->kind == NVMTL_SLOT_BUF ? b->off : 0; }
          else if (i < 160) h = (tb[(i - 32) >> 6] >> ((i - 32) & 63)) & 1 ? (b->kind == NVMTL_SLOT_TEXBUF ? (uint64_t)b->h : 0x20020) : b->kind == NVMTL_SLOT_TEX ? (uint64_t)b->h : 0x20008;
          else if (i < 192) h = b->kind == NVMTL_SLOT_SAMP ? (uint64_t)b->h : 0x20018; else h = b->kind == NVMTL_SLOT_TEX ? (uint64_t)b->h : 0x20010;
          int ruim = s->d[i].h != h || s->d[i].o != o; erros += ruim; if (i < 32) e_buf += ruim; } } }
    for (unsigned i = 0; i < c.nsets; i++) free(c.sets[i].set); free(c.sets); free(t->dc); free(t); for (nvmtl_address_page *g = c.address_pages; g;) { nvmtl_address_page *n = g->next; free(g->m); free(g); g = n; } }
  printf("%lu desenhos, %lu ligacoes erradas (%lu tabelas, %lu buffers) | novos %llu, iguais %llu, do cache %llu, escritas %llu\n", desenhos, erros, e_tab, e_buf, K[E78C_SETNEW], K[E78C_SETREUSE], K[E78C_SETCACHE], K[E78C_WRITES]);
  return erros != 0; }
'''
def roda(nome, src, env=None):
    with tempfile.TemporaryDirectory() as d:
        open(d + '/t.c', 'w').write(src)
        r = subprocess.run(['clang', '-O1', '-g', '-fsanitize=address', '-w', '-o', d + '/t', d + '/t.c'], capture_output=True, text=True)
        if r.returncode: sys.exit(r.stderr[:4000])
        r = subprocess.run([d + '/t'], capture_output=True, text=True, env={**os.environ, **(env or {})}); print(f'{nome}: {r.stdout.strip()}{r.stderr[:1500]}'); return r.returncode
def troca(a, b):
    assert a in C, a; return C.replace(a, b)
ok = roda('producao', C) == 0
ok &= roda('cache desligado', C, {'NVMTL_DESC_CACHE': '0'}) == 0
ok &= roda('controle: sem comparar o conteudo (deve errar)', troca('a->kind != b->kind || a->h != b->h || a->off != b->off', '0')) != 0
semfix = re.sub(r'    t->lastw\[which\]\[0\] &= ~\(t->chg.*?\n.*?\n', '\n', C); semfix = re.sub(r'            t->lastw\[which\]\[0\] &= ~\(t->chg[^\n]*\n[^\n]*\n', '', C)
assert semfix != C
ok &= roda('controle: codigo antigo, sem a correcao (deve errar)', semfix, {'NVMTL_DESC_CACHE': '0'}) != 0
print('PASSOU' if ok else 'FALHOU'); sys.exit(not ok)
