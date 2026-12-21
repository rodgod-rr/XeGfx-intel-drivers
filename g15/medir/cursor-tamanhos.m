#import <Cocoa/Cocoa.h>
#include <sys/sysctl.h>
#include <pthread.h>
static int reg(int a){int v=0;size_t n=sizeof v;sysctlbyname("debug.xefb_reg",&v,&n,&a,sizeof a);return v;}
static volatile int fim;
static void *grava(void*x){unsigned uc=0,ub=0,ul=0;uint64_t t0=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);long n=0;
 while(!fim){unsigned c=reg(0x70080),b=reg(0x70084),l=reg(0x700ac);n++;if(c!=uc||b!=ub||l!=ul){printf("%9.3f ctl %08x base %08x live %08x quadro %u\n",(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-t0)/1e6,c,b,l,reg(0x70040));uc=c;ub=b;ul=l;}}
 printf("amostras %ld\n",n);return 0;}
static NSCursor*mk(int s){NSImage*i=[[NSImage alloc]initWithSize:NSMakeSize(s,s)];[i lockFocus];[[NSColor redColor]set];NSRectFill(NSMakeRect(0,0,s,s));[i unlockFocus];return [[NSCursor alloc]initWithImage:i hotSpot:NSZeroPoint];}
int main(int c,char**v){@autoreleasepool{setvbuf(stdout,0,_IOFBF,1<<16);pthread_t t;
 if(c>1&&!strcmp(v[1],"so")){pthread_create(&t,0,grava,0);sleep(atoi(v[2]));fim=1;pthread_join(t,0);return 0;}
 [NSApplication sharedApplication];[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];NSPoint p=[NSEvent mouseLocation];
 NSWindow*w=[[NSWindow alloc]initWithContentRect:NSMakeRect(p.x-150,p.y-150,300,300) styleMask:0 backing:2 defer:NO];w.level=NSStatusWindowLevel;[w orderFrontRegardless];[NSApp activateIgnoringOtherApps:YES];
 int z[]={32,60,90,120,140,180,220,250,200,130,100,60,32};NSCursor*k[13];for(int i=0;i<13;i++)k[i]=mk(z[i]);
 pthread_create(&t,0,grava,0);for(int r=0;r<6;r++)for(int i=0;i<13;i++){[k[i] set];[[NSRunLoop currentRunLoop]runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.012]];}
 [[NSCursor arrowCursor]set];fim=1;pthread_join(t,0);}}
