#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
int main(){@autoreleasepool{id<MTLDevice> d=nil;for(id<MTLDevice> x in MTLCopyAllDevices())if([x.name containsString:@"Intel"])d=x;NSError*e=nil;
 id<MTLLibrary> l=[d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;struct A{float3 v[[attribute(0)]];};kernel void k(A a[[stage_in]],device packed_float3*o[[buffer(0)]],uint i[[thread_position_in_grid]]){o[i]=a.v;}" options:nil error:&e];
 MTLComputePipelineDescriptor*p=[MTLComputePipelineDescriptor new];p.computeFunction=[l newFunctionWithName:@"k"];MTLStageInputOutputDescriptor*s=[MTLStageInputOutputDescriptor stageInputOutputDescriptor];s.attributes[0].format=MTLAttributeFormatHalf3;s.attributes[0].bufferIndex=1;s.layouts[1].stride=8;s.layouts[1].stepFunction=MTLStepFunctionThreadPositionInGridX;p.stageInputDescriptor=s;
 id<MTLComputePipelineState> ps=[d newComputePipelineStateWithDescriptor:p options:0 reflection:nil error:&e];if(!ps){printf("RECUSADO %s\n",e.localizedDescription.UTF8String);return 1;}
 id<MTLBuffer> in=[d newBufferWithLength:64*8 options:0],o=[d newBufferWithLength:64*12 options:0];_Float16*h=in.contents;for(int i=0;i<64;i++){h[4*i]=i*.5f;h[4*i+1]=-i;h[4*i+2]=i+.25f;h[4*i+3]=999;}
 id<MTLCommandBuffer> cb=[[d newCommandQueue] commandBuffer];id<MTLComputeCommandEncoder> c=[cb computeCommandEncoder];[c setComputePipelineState:ps];[c setBuffer:o offset:0 atIndex:0];[c setBuffer:in offset:0 atIndex:1];[c setStageInRegion:MTLRegionMake1D(0,64)];[c dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:MTLSizeMake(8,1,1)];[c endEncoding];[cb commit];[cb waitUntilCompleted];
 float*f=o.contents;int ok=0;for(int i=0;i<64;i++)ok+=f[3*i]==i*.5f&&f[3*i+1]==-i&&f[3*i+2]==i+.25f;printf("%d de 64 elementos half3 certos\n",ok);}}
