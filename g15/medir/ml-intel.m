#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
// a resposta nova do plugin compilado, posta no dispositivo do sistema, chamada pela MPS de verdade
int main(int c,char**v){ @autoreleasepool{ if(!dlopen(v[1],RTLD_NOW|RTLD_LOCAL)){puts(dlerror());return 1;}
 IMP n=method_getImplementation(class_getInstanceMethod(objc_getClass("XeMTLDevice"),@selector(isLowPower))); Dl_info d; dladdr((void*)n,&d); printf("resposta de %s\n",strrchr(d.dli_fname,'/')+1);
 id<MTLDevice> u=nil; for(id<MTLDevice> x in MTLCopyAllDevices()) if([x.name containsString:@"Intel"]) u=x; method_setImplementation(class_getInstanceMethod(object_getClass(u),@selector(isLowPower)),n);
 dlopen("/System/Library/Frameworks/MetalPerformanceShaders.framework/MetalPerformanceShaders",RTLD_NOW); id<MTLDevice>(*f)(NSUInteger)=dlsym(RTLD_DEFAULT,"MPSGetPreferredDevice");
 printf("MPS escolhe %.12s | o app le lowPower %d\n",f(0).name.UTF8String,u.isLowPower);} }
