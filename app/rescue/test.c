// Loads XeGfxRescue.efi as a firmware would and runs it on a pretend NVRAM: test file.efi
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#define MS __attribute__((ms_abi))
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
static struct { char n[40]; u8 v, on; } var[4]; static char text[4000]; static u16 key; static int refuse, badGuid; static u16 opts[40]; static u32 optLen; static u8 li[96];
static const u8 G[16] = {0x10,0x61,0x43,0x7c,0x2a,0xab,0xbb,0x4b,0xa8,0x80,0xfe,0x41,0x99,0x5c,0x9f,0x82};
static int slot(const u16 *n, const void *g) { char b[40] = {0}; for (int i = 0; n[i] && i < 39; i++) b[i] = (char)n[i]; if (memcmp(g, G, 16)) badGuid = 1;
    for (int i = 0; i < 4; i++) { if (!strcmp(var[i].n, b)) return i; if (!var[i].n[0]) { strcpy(var[i].n, b); return i; } } abort(); }
static MS u64 out(void *s, const u16 *t) { size_t n = strlen(text); while (*t && n < sizeof text - 1) text[n++] = (char)*t++; text[n] = 0; return 0; }
static MS u64 rkey(void *s, u16 *k) { if (!key) return 0x8000000000000006ULL; k[0] = 0; k[1] = key; key = 0; return 0; }
static MS u64 stall(u64 us) { return 0; }
static MS u64 handle(void *h, const void *g, void **o) { *o = li; return 0; }
static MS u64 getv(const u16 *n, const void *g, u32 *a, u64 *s, void *d) { int i = slot(n, g); if (!var[i].on) return 0x800000000000000eULL; *s = 1; *(u8 *)d = var[i].v; return 0; }
static MS u64 setv(const u16 *n, const void *g, u32 a, u64 s, const void *d) { int i = slot(n, g); if (refuse) return 0x8000000000000008ULL; if (a != 7) abort();
    if (!s) { if (!var[i].on) return 0x800000000000000eULL; var[i].on = 0; return 0; } var[i].on = 1; var[i].v = *(const u8 *)d; return 0; }
static int bad; static void t(const char *n, int ok) { printf("%s %s\n", ok ? "ok   " : "FAIL ", n); bad += !ok; }
static int is(const char *n, int v) { for (int i = 0; i < 4; i++) if (!strcmp(var[i].n, n)) return v < 0 ? !var[i].on : var[i].on && var[i].v == v; return v < 0; }
int main(int c, char **v)
{
    static u8 f[1 << 20]; FILE *h = fopen(v[1], "rb"); size_t n = fread(f, 1, sizeof f, h); u32 pe = *(u32 *)(f + 60), size = *(u32 *)(f + pe + 24 + 56); int ns = *(u16 *)(f + pe + 6);
    u8 *m = mmap(0, size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0); memcpy(m, f, 0x1000); u32 next = 0x1000;
    for (int i = 0; i < ns; i++) { u32 *s = (u32 *)(f + pe + 24 + 240 + 40 * i + 8); if (s[1] != next || s[3] + s[2] > n) t("section layout", 0); next = s[1] + s[0]; memcpy(m + s[1], f + s[3], s[2]); }
    t("sections follow each other and fill the image", next == size && n == size);
    mprotect(m, size, PROT_READ | PROT_EXEC);
    MS u64 (*entry)(void *, void *) = (void *)(m + *(u32 *)(f + pe + 24 + 16));
    void *st[16] = {0}, *o[8] = {0}, *in[8] = {0}, *rt[16] = {0}, *bs[40] = {0}; st[8] = o; st[6] = in; st[11] = rt; st[12] = bs; o[1] = out; in[1] = rkey; rt[9] = getv; rt[11] = setv; bs[19] = handle; bs[31] = stall;
    #define RUN(s, k) do { optLen = 0; for (const char *q = s; *q; q++) opts[optLen++] = *q; if (optLen) opts[optLen++] = 0; *(u32 *)(li + 48) = optLen * 2; *(void **)(li + 56) = optLen ? opts : 0; key = k; text[0] = 0; t("returns to the picker", entry(0, st) == 0); } while (0)
    RUN("off", 0); t("off: both counts", is("xegfx-boot-starts", 0x81) && is("xeintelfb-starts", 0x82) && strstr(text, "stay OFF"));
    RUN("off", 0); t("off twice: the same", is("xegfx-boot-starts", 0x81) && is("xeintelfb-starts", 0x82));
    RUN("", 0); t("no options, no key: nothing", is("xegfx-boot-starts", 0x81) && strstr(text, "Nothing was changed"));
    RUN("on", 0); t("on: both gone", is("xegfx-boot-starts", -1) && is("xeintelfb-starts", -1) && strstr(text, "start again"));
    RUN("on", 0); t("on twice: no error", !strstr(text, "FAILED"));
    RUN("", '1'); t("key 1: off", is("xegfx-boot-starts", 0x81)); RUN("", '2'); t("key 2: on", is("xegfx-boot-starts", -1));
    RUN("-v online offer", 'x'); t("other words are not commands", is("xegfx-boot-starts", -1) && strstr(text, "Nothing was changed"));
    refuse = 1; RUN("off", 0); t("a firmware that refuses is reported", strstr(text, "FAILED") != 0);
    t("only Apple's variable space", !badGuid); return bad != 0;
}
