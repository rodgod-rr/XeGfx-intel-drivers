// Programa sem Metal que abre N sessoes de codificacao HEVC seguidas e diz qual codificador cada uma recebeu.
//   clang -O1 g15/medir/tres-hevc.c -o out/tres-hevc -framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework VideoToolbox && out/tres-hevc [n=3]
// Certo: todas com o mesmo (o da Apple). Antes de 963d05c a 1a dava Apple e as outras org.xegfx.
#include <VideoToolbox/VideoToolbox.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void cb(void *a, void *b, OSStatus s, VTEncodeInfoFlags f, CMSampleBufferRef x) { (void)a; (void)b; (void)s; (void)f; (void)x; }
int main(int c, char **v) { const int n = c > 1 ? atoi(v[1]) : 3; char um[200] = "", id[200]; int dif = 0;
    for (int i = 0; i < n; i++) { VTCompressionSessionRef s = NULL; const OSStatus r = VTCompressionSessionCreate(NULL, 1280, 720, kCMVideoCodecType_HEVC, NULL, NULL, NULL, cb, NULL, &s);
        CFStringRef e = NULL; id[0] = 0; if (s) VTSessionCopyProperty(s, kVTCompressionPropertyKey_EncoderID, NULL, &e); if (e) { CFStringGetCString(e, id, sizeof id, kCFStringEncodingUTF8); CFRelease(e); }
        printf("sessao %d: %d %s\n", i + 1, (int)r, id); if (!i) snprintf(um, sizeof um, "%s", id); else dif |= strcmp(um, id) != 0; if (s) { VTCompressionSessionInvalidate(s); CFRelease(s); } }
    puts(dif ? "DIFERENTES" : "iguais"); return dif; }
