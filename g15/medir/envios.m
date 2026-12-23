// envios N: N command buffers com uma copia de 64 KB, na UHD, um de cada vez (usado por vazamento.sh)
#import <Metal/Metal.h>
int main(int c, char **v) { @autoreleasepool { int n = atoi(v[1]); id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x;
 id q = [d newCommandQueue]; id<MTLBuffer> a = [d newBufferWithLength:65536 options:0], b = [d newBufferWithLength:65536 options:0];
 for (int i = 0; i < n; i++) @autoreleasepool { id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLBlitCommandEncoder> e = [cb blitCommandEncoder]; [e copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:65536]; [e endEncoding]; [cb commit]; [cb waitUntilCompleted]; if (cb.error) { NSLog(@"%@", cb.error); return 1; } }
 printf("%s: %d ok\n", d.name.UTF8String, n); } }
