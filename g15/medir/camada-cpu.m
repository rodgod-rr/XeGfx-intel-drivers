// O que le pela CPU uma camada que a GPU acabou de desenhar: renderInContext depois da transacao e sem ela, e metade da camada refeita
// pela CPU por cima do que a GPU acabou de desenhar. Compara com o mesmo desenho feito so pela CPU, ponto a ponto. Rodar com PLUGIN e NVMTL_READER_WAITS=0, =2 e =3 (sem a protecao: tem de dar erro). 2o argumento: quantas figuras.
//   clang -fobjc-arc -O2 -framework Cocoa -framework QuartzCore -framework Metal g15/medir/camada-cpu.m -o out/camada-cpu
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
static int figuras = 900;
enum { W = 1400, H = 900 };
@interface C : CALayer { @public int n; } @end
@implementation C
- (void)drawInContext:(CGContextRef)g { CGRect r = CGContextGetClipBoundingBox(g); CGContextSetRGBFillColor(g, 1, 1, 1, 1); CGContextFillRect(g, r);
  for (int i = 0; i < figuras; i++) { CGContextSetRGBFillColor(g, ((i * 37 + n * 11) & 255) / 255., ((i * 91 + n * 53) & 255) / 255., ((i * 17 + n * 29) & 255) / 255., .5); CGContextFillEllipseInRect(g, CGRectMake((i * 97 + n * 13) % W - 60, (i * 53 + n * 7) % H - 60, 190, 150)); }
  CGContextSetRGBFillColor(g, (n & 1), (n >> 1) & 1, (n >> 2) & 1, 1); CGContextFillRect(g, CGRectMake(W / 2 - 150, 0, 300, H)); }
@end
static CGContextRef bmp(void) { CGColorSpaceRef s = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); CGContextRef c = CGBitmapContextCreate(0, W, H, 8, W * 4, s, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little); CGColorSpaceRelease(s); return c; }
static int faixa2(CGContextRef c, int n, int y0, int y1) { const uint8_t *p = CGBitmapContextGetData(c); int e = 0; for (int y = y0 + 4; y < y1 - 4; y += 3) for (int x = W / 2 - 146; x < W / 2 + 146; x += 5) { const uint8_t *q = p + y * W * 4 + x * 4; if (abs(q[2] - 255 * (n & 1)) > 40 || abs(q[1] - 255 * ((n >> 1) & 1)) > 40 || abs(q[0] - 255 * ((n >> 2) & 1)) > 40) e++; } return e; }
static int faixa(CGContextRef c, int n) { return faixa2(c, n, 0, H); }
int main(int c, char **v) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1; [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  NSWindow *w = [[NSWindow alloc] initWithContentRect:NSMakeRect(60, 60, W, H) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO]; NSView *vw = w.contentView; C *l = [C layer]; l.frame = CGRectMake(0, 0, W, H); l.contentsScale = 1; l.drawsAsynchronously = YES; vw.layer = l; vw.wantsLayer = YES; [w orderFrontRegardless]; [CATransaction flush];
  int e[4] = { 0 }, voltas = c > 1 ? atoi(v[1]) : 60; if (c > 2) figuras = atoi(v[2]); double t[1000];
  for (int i = 1; i <= voltas; i++) @autoreleasepool { l->n = i; [CATransaction begin]; [CATransaction setDisableActions:YES]; [l setNeedsDisplay]; const double a = CACurrentMediaTime(); [l displayIfNeeded]; [CATransaction commit]; [CATransaction flush]; if (i <= 1000) t[i - 1] = CACurrentMediaTime() - a;
    CGContextRef g = bmp(); [l renderInContext:g]; e[0] += faixa(g, i) > 0; CGContextRelease(g);
    l->n = i + 1; [l setNeedsDisplay]; [l displayIfNeeded]; { CGContextRef h = bmp(); [l renderInContext:h]; e[1] += faixa(h, i + 1) > 0; CGContextRelease(h); }   // sem transacao no meio
   
    l.drawsAsynchronously = NO; l->n = i + 2; [l setNeedsDisplayInRect:CGRectMake(0, 0, W, H / 2)]; [l displayIfNeeded]; { CGContextRef h = bmp(); [l renderInContext:h]; const int b = faixa2(h, i + 2, H / 2, H), a1 = faixa2(h, i + 1, 0, H / 2), a2 = faixa2(h, i + 2, 0, H / 2), a = a1 < a2 ? a1 : a2;   // a outra metade: a antiga ou refeita, mas inteira
      e[2] += a > 0 || b > 0; if (getenv("VE")) printf("%d %d | ", a, b); CGContextRelease(h); } [CATransaction flush]; l.drawsAsynchronously = YES;   // metade pela CPU por cima do que a GPU acabou de desenhar
    CGWindowID id = (CGWindowID)w.windowNumber; (void)id; }
  qsort_b(t, voltas, sizeof *t, ^int(const void *x, const void *y) { double d = *(double *)x - *(double *)y; return d > 0 ? 1 : d < 0 ? -1 : 0; });
  printf("voltas %d | erradas: copia depois da transacao %d, sem transacao %d, metade pela CPU %d | display (mediana) %.2f ms\n", voltas, e[0], e[1], e[2], t[voltas / 2] * 1e3); return 0; } }
