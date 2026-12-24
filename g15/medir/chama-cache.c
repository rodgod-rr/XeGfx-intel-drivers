// Quem chama o que dentro de um framework do cache compartilhado, sem depurador: le o texto ja carregado neste processo.
//   clang -O2 g15/medir/chama-cache.c -o out/chama-cache
//   out/chama-cache <framework> dentro <pedaco do nome>   chamadas (call/jmp rel32) e seletores usados por essas funcoes
//   out/chama-cache <framework> quem <simbolo exato>      funcoes que chamam esse simbolo; quem-sel <seletor>
// So x86_64. Varre byte a byte, entao pode haver uma chamada falsa; os nomes saem do dladdr.
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static const uint8_t *t0; static unsigned long tn;
static const char *nome(const void *p, uintptr_t *ini) { static Dl_info i; if (!dladdr(p, &i) || !i.dli_sname) return 0; if (ini) *ini = (uintptr_t)i.dli_saddr; return i.dli_sname; }
static const void *segue(const uint8_t *d) { for (int k = 0; k < 3; k++) if (d[0] == 0xff && d[1] == 0x25) d = *(const uint8_t *const *)(d + 6 + *(const int32_t *)(d + 2)); else break; return d; }   // stub -> alvo
static int texto(const char *s) { for (int i = 0; i < 90; i++) { const unsigned char c = s[i]; if (!c) return i > 1; if (c < 33 || c > 126) return 0; } return 0; }
extern const void *_dyld_get_shared_cache_range(size_t *);
static int cache(const void *q) { static const char *b; static size_t n; if (!b) b = _dyld_get_shared_cache_range(&n); return (const char *)q >= b && (const char *)q + 96 < b + n; }
static const char *sel(const uint8_t *p) { const uint8_t *q = p + 7 + *(const int32_t *)(p + 3); if (!cache(q)) return 0;   // os seletores moram fora das imagens: dladdr nao os acha
  const char *s = p[1] == 0x8d ? (const char *)q : *(const char *const *)q; return cache(s) && texto(s) ? s : 0; }
int main(int c, char **v) { if (c < 4) return 1; char f[300]; snprintf(f, 300, "/System/Library/Frameworks/%s.framework/%s", v[1], v[1]); if (!dlopen(f, 2)) { snprintf(f, 300, "/System/Library/PrivateFrameworks/%s.framework/%s", v[1], v[1]); if (!dlopen(f, 2)) return 2; }
  const struct mach_header_64 *h = 0; for (uint32_t i = 0; i < _dyld_image_count(); i++) { const char *n = _dyld_get_image_name(i), *b = strrchr(n, '/'); if (b && !strcmp(b + 1, v[1])) h = (const void *)_dyld_get_image_header(i); } if (!h) return 3;
  t0 = getsectiondata(h, "__TEXT", "__text", &tn); if (!t0) return 4; const int dentro = !strcmp(v[2], "dentro"), porsel = !strcmp(v[2], "quem-sel"); uintptr_t ult = 0, ini = 0; const char *fn = 0; char ja[4096] = "";
  for (const uint8_t *p = t0; p + 7 < t0 + tn; p++) { const int ch = p[0] == 0xe8 || p[0] == 0xe9, ls = p[0] == 0x48 && (p[1] == 0x8d || p[1] == 0x8b) && p[2] == 0x35;
    if (dentro && !((uintptr_t)p & 15)) { fn = nome(p, &ini); if (fn && strstr(fn, v[3]) && ini != ult) { ult = ini; printf("== %s\n", fn); } }
    if (!ch && !ls) continue; if (dentro && !(fn && strstr(fn, v[3]))) continue;
    if (ls) { const char *s = sel(p); if (!s || (!dentro && (!porsel || strcmp(s, v[3])))) continue; if (dentro) printf("   +%lx  [%s]\n", (long)((uintptr_t)p - ini), s); else { const char *n = nome(p, &ini); if (n && ini != ult) { ult = ini; puts(n); } } continue; }
    const uint8_t *d = p + 5 + *(const int32_t *)(p + 1); if (d < t0 - (1ull << 31) || d > t0 + (1ull << 31)) continue; Dl_info i; if (!dladdr(d, &i)) continue;
    if (d[0] == 0x48 && (d[1] == 0x8b || d[1] == 0x8d) && d[2] == 0x35) { const char *s = sel(d);   // objc_msgSend$seletor: carrega o seletor e pula
      if (s && dentro) printf("   +%lx  [%s]\n", (long)((uintptr_t)p - ini), s); else if (s && porsel && !strcmp(s, v[3])) { const char *n = nome(p, &ini); if (n && ini != ult) { ult = ini; puts(n); } } continue; }
    if (porsel) continue; const void *a = segue(d); uintptr_t x; const char *n = nome(a, &x); if (!n || x != (uintptr_t)a) continue;
    if (dentro) { if (x < ini || x > (uintptr_t)p + 4096 || strcmp(n, fn)) printf("   +%lx  %s\n", (long)((uintptr_t)p - ini), n); }
    else if (!strcmp(n, v[3])) { const char *m = nome(p, &ini); if (m && ini != ult) { ult = ini; puts(m); } } }
  (void)ja; return 0; }
