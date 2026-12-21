#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
int main(int c,char**v){@autoreleasepool{id<MTLDevice> d=nil;for(id<MTLDevice> x in MTLCopyAllDevices())if([x.name containsString:@"Intel"])d=x;NSError*e=nil;
 NSMutableString*s=[NSMutableString stringWithString:@"#include <metal_stdlib>\nusing namespace metal;\nstruct Env{thread texture2d<float>*t;thread sampler*s;};struct Envs{array<Env,16> u;};struct In{int p[[flat]];float2 uv;};struct Out{float4 c[[color(0)]];};struct V{float4 pos[[position]];int p[[flat]];float2 uv;};\nvertex V vs(uint i[[vertex_id]],uint n[[instance_id]]){V o;float2 q=float2(i&1,i>>1);o.pos=float4((float(n)+q.x)/8.0-1.0,q.y*2-1,0,1);o.p=int(n);o.uv=float2(.5);return o;}\nstatic __attribute__((noinline)) void pick(thread Out&o,thread In&i,thread Envs&e){o.c=float4(0);\n"];
 for(int i=0;i<16;i++)[s appendFormat:@"%s if(i.p==%d)o.c=e.u[%d].t->sample(*e.u[%d].s,i.uv);\n",i?"else":"",i,i,i];
 [s appendString:@"}\nfragment Out fs(V x[[stage_in]],array<texture2d<float>,16> t[[texture(0)]],array<sampler,16> s[[sampler(0)]]){In i;i.p=x.p;i.uv=x.uv;Envs e;\n"];
 for(int i=0;i<16;i++)[s appendFormat:@"e.u[%d].t=&t[%d];e.u[%d].s=&s[%d];",i,i,i,i];[s appendString:@"Out o;pick(o,i,e);return o;}\n"];
 id<MTLLibrary> l=[d newLibraryWithSource:s options:nil error:&e];if(!l){printf("LIB %s\n",e.localizedDescription.UTF8String);return 1;}
 MTLRenderPipelineDescriptor*p=[MTLRenderPipelineDescriptor new];p.vertexFunction=[l newFunctionWithName:@"vs"];p.fragmentFunction=[l newFunctionWithName:@"fs"];p.colorAttachments[0].pixelFormat=MTLPixelFormatRGBA8Unorm;
 id<MTLRenderPipelineState> ps=p.fragmentFunction?[d newRenderPipelineStateWithDescriptor:p error:&e]:nil;if(!ps){printf("RECUSADO %s\n",e.localizedDescription.UTF8String);return 1;}
 MTLTextureDescriptor*td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:160 height:4 mipmapped:NO];td.usage=5;id<MTLTexture> rt=[d newTextureWithDescriptor:td];
 id<MTLCommandBuffer> cb=[[d newCommandQueue] commandBuffer];MTLRenderPassDescriptor*rp=[MTLRenderPassDescriptor new];rp.colorAttachments[0].texture=rt;rp.colorAttachments[0].loadAction=2;rp.colorAttachments[0].storeAction=1;
 id<MTLRenderCommandEncoder> en=[cb renderCommandEncoderWithDescriptor:rp];[en setRenderPipelineState:ps];id<MTLSamplerState> sm=[d newSamplerStateWithDescriptor:[MTLSamplerDescriptor new]];
 MTLTextureDescriptor*t1=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];
 for(int i=0;i<16;i++){id<MTLTexture> t=[d newTextureWithDescriptor:t1];uint8_t px[4]={(uint8_t)(10+i*15),(uint8_t)(250-i*15),(uint8_t)(i*7),255};[t replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:px bytesPerRow:4];[en setFragmentTexture:t atIndex:i];[en setFragmentSamplerState:sm atIndex:i];}
 [en drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:16];[en endEncoding];[cb commit];[cb waitUntilCompleted];
 uint8_t o[160*4*4];[rt getBytes:o bytesPerRow:640 fromRegion:MTLRegionMake2D(0,0,160,4) mipmapLevel:0];int ok=0;for(int i=0;i<16;i++){uint8_t*q=o+640+(i*10+5)*4;if(q[0]==10+i*15&&q[1]==250-i*15&&q[2]==i*7)ok++;else printf("pagina %d: %d %d %d\n",i,q[0],q[1],q[2]);}
 printf("%d de 16 paginas certas\n",ok);}}
