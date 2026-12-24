// Trabalho continuo na GPU com conta que se confere: cada envio soma 1 em 1 milhao de numeros e pinta uma textura. Se um envio se perder, repetir ou
// falhar enquanto o driver desliga e religa a GPU, o total nao bate. Usado por gpu-religa.sh.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/gpu-religa.m -o out/gpu-religa ;  out/gpu-religa [segundos]
#import <Metal/Metal.h>
int main(int c, char **v) { @autoreleasepool {
    const double S = c > 1 ? atof(v[1]) : 3; const NSUInteger N = 1 << 20;
    id<MTLDevice> D = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1;
    id<MTLCommandQueue> Q = [D newCommandQueue]; NSError *er = nil;
    id<MTLLibrary> l = [D newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; kernel void soma(device uint*b[[buffer(0)]],uint i[[thread_position_in_grid]]){b[i]+=1;}"
        "kernel void pinta(texture2d<float,access::write> t[[texture(0)]],constant uint&n[[buffer(0)]],uint2 p[[thread_position_in_grid]]){t.write(float4((n&255)/255.0,(p.x&255)/255.0,(p.y&255)/255.0,1),p);}" options:nil error:&er];
    if (!l) return puts(er.description.UTF8String), 1;
    id<MTLComputePipelineState> a = [D newComputePipelineStateWithFunction:[l newFunctionWithName:@"soma"] error:&er], b = [D newComputePipelineStateWithFunction:[l newFunctionWithName:@"pinta"] error:&er];
    if (!a || !b) return puts(er.description.UTF8String), 1;
    id<MTLBuffer> B = [D newBufferWithLength:N * 4 options:MTLResourceStorageModePrivate], R = [D newBufferWithLength:N * 4 options:MTLResourceStorageModeShared];
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:512 height:512 mipmapped:NO]; d.usage = MTLTextureUsageShaderWrite; d.storageMode = MTLStorageModePrivate;
    id<MTLTexture> T = [D newTextureWithDescriptor:d]; id<MTLBuffer> P = [D newBufferWithLength:512 * 512 * 4 options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> z = [Q commandBuffer]; id<MTLBlitCommandEncoder> e0 = [z blitCommandEncoder]; [e0 fillBuffer:B range:NSMakeRange(0, N * 4) value:0]; [e0 endEncoding]; [z commit];
    dispatch_semaphore_t s = dispatch_semaphore_create(3); __block _Atomic int erros = 0; __block NSString *msg = nil; uint32_t n = 0; double maior = 0;
    const CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent(); __block CFAbsoluteTime ult = t0; __block double pausa = 0;
    while (CFAbsoluteTimeGetCurrent() - t0 < S) @autoreleasepool { dispatch_semaphore_wait(s, DISPATCH_TIME_FOREVER); n++;
        const CFAbsoluteTime k = CFAbsoluteTimeGetCurrent(); id<MTLCommandBuffer> q = [Q commandBuffer]; id<MTLComputeCommandEncoder> e = [q computeCommandEncoder];
        [e setComputePipelineState:a]; [e setBuffer:B offset:0 atIndex:0]; [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [e setComputePipelineState:b]; [e setTexture:T atIndex:0]; [e setBytes:&n length:4 atIndex:0]; [e dispatchThreads:MTLSizeMake(512, 512, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)]; [e endEncoding];
        [q addCompletedHandler:^(id<MTLCommandBuffer> x) { if (x.status != MTLCommandBufferStatusCompleted) { erros++; msg = x.error.localizedDescription; }
            const CFAbsoluteTime f = CFAbsoluteTimeGetCurrent(); if (f - ult > pausa) pausa = f - ult; ult = f; dispatch_semaphore_signal(s); }];
        [q commit]; const double m = CFAbsoluteTimeGetCurrent() - k; if (m > maior) maior = m; }
    z = [Q commandBuffer]; id<MTLBlitCommandEncoder> e = [z blitCommandEncoder]; [e copyFromBuffer:B sourceOffset:0 toBuffer:R destinationOffset:0 size:N * 4];
    [e copyFromTexture:T sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(512, 512, 1) toBuffer:P destinationOffset:0 destinationBytesPerRow:2048 destinationBytesPerImage:2048 * 512];
    [e endEncoding]; [z commit]; [z waitUntilCompleted]; if (z.status != MTLCommandBufferStatusCompleted) { erros++; msg = z.error.localizedDescription; }
    NSUInteger ruim = 0, px = 0; const uint32_t *r = R.contents; for (NSUInteger i = 0; i < N; i++) ruim += r[i] != n;
    const uint8_t *p = P.contents; for (int y = 0; y < 512; y++) for (int x = 0; x < 512; x++) { const uint8_t *o = p + (y * 512 + x) * 4; px += o[0] != (n & 255) || o[1] != (x & 255) || o[2] != (y & 255) || o[3] != 255; }
    printf("%u envios, %d com erro%s%s | numeros errados %lu | pixels errados %lu | maior pausa %.0f ms, maior envio %.0f ms -> %s\n", n, (int)erros, msg ? ": " : "", msg ? msg.UTF8String : "",
        (unsigned long)ruim, (unsigned long)px, pausa * 1e3, maior * 1e3, erros || ruim || px ? "FALHA" : "ok");
    return erros || ruim || px; } }
