#import <Foundation/Foundation.h>
#import <CoreImage/CoreImage.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
int main(int c,char**v){@autoreleasepool{
 NSURL*u=[NSURL fileURLWithPath:@(v[1])]; NSString*q=@(v[2]);
 CGImageSourceRef s=CGImageSourceCreateWithURL((__bridge CFURLRef)u,NULL);
 printf("tipo %s, imagens %zu\n",s?[(__bridge NSString*)CGImageSourceGetType(s) UTF8String]:"-",s?CGImageSourceGetCount(s):0);
 if([q isEqual:@"io"]){ CGImageRef g=CGImageSourceCreateImageAtIndex(s,0,NULL);
  printf("CGImage %p classe %s %zux%zu\n",g,g?object_getClassName((__bridge id)g):"-",g?CGImageGetWidth(g):0,g?CGImageGetHeight(g):0);
  if(g){ CIImage*i=[[CIImage alloc]initWithCGImage:g options:nil]; printf("CIImage %s\n",i?"ok":"nil"); CFDataRef d=CGDataProviderCopyData(CGImageGetDataProvider(g)); printf("dados %ld\n",d?CFDataGetLength(d):-1);} return 0;}
 CIContext*x=nil;
 if([q isEqual:@"cpu"]) x=[CIContext contextWithOptions:@{kCIContextUseSoftwareRenderer:@YES}];
 else for(id<MTLDevice>d in MTLCopyAllDevices()){ BOOL nv=[d.name containsString:@"NVIDIA"]; if(nv==[q isEqual:@"rtx"]){x=[CIContext contextWithMTLDevice:d];printf("placa %s\n",d.name.UTF8String);break;} }
 CIRAWFilter*f=[CIRAWFilter filterWithImageURL:u]; CIImage*o=f.outputImage;
 printf("filtro %s saida %s %.0fx%.0f\n",f?"ok":"nil",o?"ok":"nil",o.extent.size.width,o.extent.size.height); if(!o||!x)return 2;
 o=[o imageByApplyingTransform:CGAffineTransformMakeScale(.25,.25)];
 NSDate*t=NSDate.date; CGImageRef g=[x createCGImage:o fromRect:CGRectIntegral(o.extent)];
 printf("render %s em %.2f s\n",g?"ok":"FALHOU",-t.timeIntervalSinceNow);
 if(g){CGImageDestinationRef e=CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:@(v[3])],CFSTR("public.png"),1,NULL);CGImageDestinationAddImage(e,g,NULL);CGImageDestinationFinalize(e);}
}return 0;}
