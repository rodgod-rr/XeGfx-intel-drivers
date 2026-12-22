#import <Metal/Metal.h>
#import <objc/runtime.h>
// FINGE="i.lowPower=0,n.headless=1": muda atributos dos dispositivos so neste processo
__attribute__((constructor)) static void ini(void){ @autoreleasepool{ const char*e=getenv("FINGE"); if(!e) return; NSArray*a=MTLCopyAllDevices();
 for(NSString*r in [@(e) componentsSeparatedByString:@","]){ if(r.length<5) continue; BOOL nv=[r hasPrefix:@"n."]; NSArray*kv=[[r substringFromIndex:2] componentsSeparatedByString:@"="]; BOOL v=[kv[1] boolValue]; NSString*k=kv[0]; SEL s=NSSelectorFromString([@"is" stringByAppendingString:[[k substringToIndex:1].uppercaseString stringByAppendingString:[k substringFromIndex:1]]]);
  for(id<MTLDevice> d in a) if([d.name containsString:@"NVIDIA"]==nv){ Class c=object_getClass(d); IMP n=imp_implementationWithBlock(^BOOL(id x){return v;}); if(!class_addMethod(c,s,n,"c16@0:8")) method_setImplementation(class_getInstanceMethod(c,s),n);} } } }
