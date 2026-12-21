#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#import <objc/message.h>
#import <dlfcn.h>
@interface NSObject(P) +(id)renderer; +(id)animojiNames; +(id)animojiNamed:(id)n; +(id)neutralMemoji; +(id)randomMemoji; -(void)setAvatar:(id)a; +(id)rendererWithDevice:(id)d options:(id)o; -(id)device; -(id)imageWithSize:(CGSize)s scale:(double)k options:(id)o; -(id)snapshotWithSize:(CGSize)s deltaTime:(double)t; @end
static IMP o1,o2,o3; static void dump(MTLComputePipelineDescriptor*d){MTLStageInputOutputDescriptor*s=d.stageInputDescriptor;if(!s)return;
 NSMutableString*m=[NSMutableString string];for(int i=0;i<31;i++){MTLAttributeDescriptor*a=s.attributes[i];if(a.format)[m appendFormat:@" a%d fmt %lu buf %lu off %lu;",i,(unsigned long)a.format,(unsigned long)a.bufferIndex,(unsigned long)a.offset];}
 for(int i=0;i<31;i++){MTLBufferLayoutDescriptor*l=s.layouts[i];if(l.stride)[m appendFormat:@" L%d stride %lu step %lu rate %lu;",i,(unsigned long)l.stride,(unsigned long)l.stepFunction,(unsigned long)l.stepRate];}
 if(m.length)printf("STAGEIN %s:%s idx %lu\n",d.computeFunction.name.UTF8String,m.UTF8String,(unsigned long)s.indexType);}
static id h1(id s,SEL c,MTLComputePipelineDescriptor*d,NSUInteger op,id*r,NSError**e){dump(d);id x=((id(*)(id,SEL,id,NSUInteger,id*,NSError**))o1)(s,c,d,op,r,e);if(!x)printf("FALHOU %s: %s\n",d.computeFunction.name.UTF8String,e&&*e?[[*e localizedDescription] UTF8String]:"");return x;}
static void h2(id s,SEL c,MTLComputePipelineDescriptor*d,NSUInteger op,id b){dump(d);((void(*)(id,SEL,id,NSUInteger,id))o2)(s,c,d,op,b);}
int main(int c,char**v){@autoreleasepool{setbuf(stdout,NULL);
 id<MTLDevice> dev=nil;for(id<MTLDevice> x in MTLCopyAllDevices())if([x.name containsString:@"Intel"])dev=x;if(!dev){puts("sem Intel");return 1;}printf("%s\n",dev.name.UTF8String);
 Method m=class_getInstanceMethod([dev class],@selector(newComputePipelineStateWithDescriptor:options:reflection:error:));if(m)o1=method_setImplementation(m,(IMP)h1);
 m=class_getInstanceMethod([dev class],@selector(newComputePipelineStateWithDescriptor:options:completionHandler:));if(m)o2=method_setImplementation(m,(IMP)h2);
 dlopen("/System/Library/PrivateFrameworks/AvatarKit.framework/AvatarKit",RTLD_NOW);
 id a=nil;if(c>1&&strcmp(v[1],"memoji"))a=[objc_getClass("AVTAnimoji") animojiNamed:@(v[1])];else a=[objc_getClass("AVTMemoji") neutralMemoji];
 printf("avatar %s\n",[[a description] UTF8String]);
 id b=[objc_getClass("AVTSnapshotBuilder") new];[b setAvatar:a];
 for(int i=0;i<2;i++){NSImage*im=[b imageWithSize:CGSizeMake(256,256) scale:1 options:nil];printf("quadro %d %s em %s\n",i,[[im description] UTF8String],[[[[b renderer] device] name] UTF8String]);
  if(im&&i==1){NSBitmapImageRep*q=[NSBitmapImageRep imageRepWithData:[im TIFFRepresentation]];[[q representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:c>2?@(v[2]):@"memoji.png" atomically:YES];}}
}}
