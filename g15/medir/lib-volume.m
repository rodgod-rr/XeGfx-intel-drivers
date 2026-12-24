// Abre uma biblioteca Metal pelo caminho e diz quanto levou: a soma do arquivo guardada tem de valer mesmo quando o disco muda de número.
#import <Metal/Metal.h>
#include <sys/stat.h>
#include <dlfcn.h>
int main(int c, char **v) { @autoreleasepool {
    if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
    for (id<MTLDevice> d in MTLCopyAllDevices()) { if (![d.name containsString:@"Intel"]) continue;
        struct stat s; stat(v[1], &s); NSError *e; const uint64_t t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        id<MTLLibrary> l = [d newLibraryWithURL:[NSURL fileURLWithPath:@(v[1])] error:&e];
        printf("disco %#x: %s, %lu funcoes, %.1f ms\n", s.st_dev, l ? "aberta" : e.localizedDescription.UTF8String, (unsigned long)l.functionNames.count, (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t) / 1e6); }
} usleep(300000); return c < 2; }
