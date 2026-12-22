// Editor de Memoji sem o editor: troca caracteristicas e cores no MESMO avatar e fotografa no mesmo renderizador (como a previa do
// editor) e num novo (referencia). memoji-troca <pasta>      "PRESA" = a previa nao mudou e a referencia mudou
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <objc/message.h>
#import <dlfcn.h>
@interface NSObject (P) + (id)neutralMemoji; - (void)setAvatar:(id)a; - (id)renderer; - (id)device; - (id)imageWithSize:(CGSize)s scale:(double)k options:(id)o; + (NSArray *)availablePresetsForCategory:(long)c; + (NSArray *)colorPresetsForCategory:(long)c;
- (void)setPreset:(id)p forCategory:(long)c animated:(BOOL)a; - (void)setColorPreset:(id)p forCategory:(long)c; - (id)dataRepresentation; + (id)avatarWithDataRepresentation:(id)d error:(NSError **)e; @end
static NSBitmapImageRep *foto(id b) { NSImage *i = [b imageWithSize:CGSizeMake(200, 200) scale:1 options:nil]; return i ? [NSBitmapImageRep imageRepWithData:i.TIFFRepresentation] : nil; }
static double dif(NSBitmapImageRep *a, NSBitmapImageRep *b) { if (!a || !b || a.bytesPerPlane != b.bytesPerPlane) return -1; double s = 0; for (NSInteger i = 0; i < a.bytesPerPlane; i++) s += abs(a.bitmapData[i] - b.bitmapData[i]); return s / a.bytesPerPlane; }
static id novo(void) { return [NSClassFromString(@"AVTSnapshotBuilder") new]; }
int main(int c, char **v) { @autoreleasepool { setbuf(stdout, NULL); dlopen("/System/Library/PrivateFrameworks/AvatarKit.framework/AvatarKit", RTLD_NOW); Class P = NSClassFromString(@"AVTPreset"), M = NSClassFromString(@"AVTMemoji"), A = NSClassFromString(@"AVTAvatar");
  id m = [M neutralMemoji], b = novo(); [b setAvatar:m]; NSBitmapImageRep *ant = foto(b), *refa = ant; printf("GPU %s\n", [[[b renderer] device] name].UTF8String); int presas = 0, passos = 0, n = 0;
  void (^passo)(NSString *) = ^(NSString *nome) {}; (void)passo;
  NSString *dir = @(v[1]); [[ant representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[dir stringByAppendingPathComponent:@"00-ref.png"] atomically:YES];
  for (int k = 0; k < 2; k++) for (long cat = 0; cat < 40; cat++) { @autoreleasepool { NSArray *ps = nil; @try { ps = k ? [P availablePresetsForCategory:cat] : [P colorPresetsForCategory:cat]; } @catch (id x) { continue; } if (ps.count < 2) continue; id p = ps[ps.count * 2 / 3];
    @try { if (k) [m setPreset:p forCategory:cat animated:NO]; else [m setColorPreset:p forCategory:cat]; } @catch (NSException *x) { printf("cat %ld: %s\n", cat, x.reason.UTF8String); continue; }
    NSBitmapImageRep *f = foto(b); NSError *e = nil; id r = novo(); [r setAvatar:[A avatarWithDataRepresentation:[m dataRepresentation] error:&e]]; NSBitmapImageRep *rf = foto(r);
    double mud = dif(ant, f), mr = dif(refa, rf), er = dif(f, rf); int presa = mr > 0.3 && mud < mr / 4; presas += presa; passos++; n++;
    printf("%s cat %2ld (%2lu): previa mudou %6.2f  referencia mudou %6.2f  previa x referencia %6.2f %s\n", k ? "forma" : "cor  ", cat, (unsigned long)ps.count, mud, mr, er, presa ? "PRESA" : "");
    [[f representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%02d-p.png", n]] atomically:YES]; ant = f; refa = rf; } }
  printf("presas %d de %d\n", presas, passos); } }
