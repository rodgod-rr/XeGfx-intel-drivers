#import <Cocoa/Cocoa.h>
@interface V:NSView @end
@implementation V
-(BOOL)isFlipped{return YES;}
-(void)drawRect:(NSRect)r{NSRect b=self.bounds;[[NSColor whiteColor]set];NSRectFill(b);
 for(int y=0;y*40<b.size.height;y++)for(int x=0;x*40<b.size.width;x++){[[NSColor colorWithHue:(x%12)/12. saturation:.6 brightness:(y%2)?1:.8 alpha:1]set];NSRectFill(NSMakeRect(x*40+1,y*40+1,38,38));
  [[NSString stringWithFormat:@"%d,%d",x,y] drawAtPoint:NSMakePoint(x*40+4,y*40+12) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:10]}];}
 [[NSColor redColor]set];NSFrameRectWithWidth(b,6);}
@end
int main(){@autoreleasepool{[NSApplication sharedApplication];[NSApp setActivationPolicy:0];
 NSWindow*w=[[NSWindow alloc]initWithContentRect:NSMakeRect(500,300,800,500) styleMask:15 backing:2 defer:NO];w.title=@"TESTE DE ZOOM";w.contentView=[V new];w.collectionBehavior=NSWindowCollectionBehaviorFullScreenPrimary;w.contentView.layerContentsRedrawPolicy=NSViewLayerContentsRedrawDuringViewResize;
 [w makeKeyAndOrderFront:nil];[NSApp activateIgnoringOtherApps:YES];
 __block int n=0;[NSTimer scheduledTimerWithTimeInterval:2.0 repeats:YES block:^(NSTimer*t){if(++n>3)exit(0);[w toggleFullScreen:nil];}];[NSApp run];}}
