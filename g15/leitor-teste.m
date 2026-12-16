// leitor-teste <plugin> <libnvmtl_translate> <metallib>...: sai com 0 so se o plugin ler cada biblioteca Metal.
// Reproduz, sem GPU, o passo em que o WindowServer abortou em 16/12 ("translation produced nothing").
#import <Foundation/Foundation.h>
#include <dlfcn.h>
int main(int c, char **v)
{
    @autoreleasepool {
        if (c < 4) return 2;
        void *h = dlopen(v[1], RTLD_NOW), *t = dlopen(v[2], RTLD_NOW);
        if (!h || !t) { printf("dlopen: %s\n", dlerror()); return 2; }
        NSDictionary *(*le)(NSData *, NSDictionary **, NSDictionary **) = dlsym(h, "nvmtl_translate_metallib");
        int (*traduz)(const char *, const char *, uint8_t **, size_t *, char *, size_t) = dlsym(t, "nvmtl_translate");
        if (!le || !traduz) { puts("simbolo ausente"); return 2; }
        int rc = 0;
        for (int i = 3; i < c; i++) {
            NSDictionary *est = nil, *air = nil;
            NSDictionary *fns = le([NSData dataWithContentsOfFile:@(v[i])], &est, &air);
            int ok = 0, nao = 0;
            for (NSString *n in est) {
                NSString *ll = air[n]; uint8_t *o = NULL; size_t l = 0; char e[512] = "";
                if (ll && !traduz(ll.UTF8String, [est[n] UTF8String], &o, &l, e, sizeof e) && l) ok++; else nao++;
            }
            printf("%s: %lu funcoes lidas, %d traduzidas, %d recusadas\n", v[i], (unsigned long)fns.count, ok, nao);
            if (!fns.count || ok * 10 < (ok + nao) * 9) rc = 1;
        }
        return rc;
    }
}
