// O mesmo Memoji fotografado varias vezes: toda foto tem de sair igual a mais comum.
//   [NVMTL_PROCESS_ENV=1 ...] memoji-rep [pasta]     "novo" = renderizador novo a cada foto; "troca" = alterna a forma da cabeca no mesmo
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <dlfcn.h>
@interface NSObject (P) + (id)neutralMemoji; - (void)setAvatar:(id)a; - (id)renderer; - (id)device; - (id)imageWithSize:(CGSize)s scale:(double)k options:(id)o; + (NSArray *)availablePresetsForCategory:(long)c; - (void)setPreset:(id)p forCategory:(long)c animated:(BOOL)a; @end
static int cheio(id b, NSString *arq) { NSImage *i = [b imageWithSize:CGSizeMake(200, 200) scale:1 options:nil]; NSBitmapImageRep *r = [NSBitmapImageRep imageRepWithData:i.TIFFRepresentation]; if (arq) [[r representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:arq atomically:YES];
  int n = 0; for (NSInteger y = 0; y < r.pixelsHigh; y += 2) for (NSInteger x = 0; x < r.pixelsWide; x += 2) n += [r colorAtX:x y:y].alphaComponent > .5; return n; }
int main(int c, char **v) { @autoreleasepool { if (getenv("PLUGIN") && !dlopen(getenv("PLUGIN"), RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; } dlopen("/System/Library/PrivateFrameworks/AvatarKit.framework/AvatarKit", RTLD_NOW); Class B = NSClassFromString(@"AVTSnapshotBuilder"); NSString *d = c > 1 ? @(v[1]) : nil;
  printf("novo:"); for (int i = 0; i < 6; i++) { id b = [B new]; [b setAvatar:[NSClassFromString(@"AVTMemoji") neutralMemoji]]; printf(" %d", cheio(b, d ? [d stringByAppendingFormat:@"/n%d.png", i] : nil)); }
  printf(" | espera:"); for (int i = 0; i < 2; i++) { id b = [B new]; [b setAvatar:[NSClassFromString(@"AVTMemoji") neutralMemoji]]; [b renderer]; [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.5]]; printf(" %d", cheio(b, nil)); }
  id b = [B new], m = [NSClassFromString(@"AVTMemoji") neutralMemoji]; [b setAvatar:m]; NSArray *ps = [NSClassFromString(@"AVTPreset") availablePresetsForCategory:0];
  printf(" | parado:"); for (int i = 0; i < 6; i++) printf(" %d", cheio(b, nil));
  printf(" | troca:"); for (int i = 0; i < 8; i++) { [m setPreset:ps[i & 1 ? 3 : 9] forCategory:0 animated:NO]; printf(" %d", cheio(b, d ? [d stringByAppendingFormat:@"/t%d.png", i] : nil)); } puts(""); } }
