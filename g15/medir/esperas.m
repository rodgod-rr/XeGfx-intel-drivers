// Esperas restritas entre passadas (NVMTL_PASS_NARROW): sequencias sorteadas de passadas, calculos, copias e desenhos que gravam em buffer,
// cada uma lendo o que a anterior escreveu. A soma de todas as texturas e do buffer tem de ser a mesma com a chave em 0 e 1.
//   NVMTL_PROCESS_ENV=1 NVMTL_NO_FBFETCH=1 NVMTL_PASS_NARROW=0|1 PLUGIN=... esperas [sementes=40] [primeira=1]
//   clang -O2 -fobjc-arc -framework Metal -framework Foundation -framework CoreGraphics g15/medir/esperas.m -o out/esperas
#import <Metal/Metal.h>
#include <dlfcn.h>
static NSString *src = @"#include <metal_stdlib>\nusing namespace metal; struct V { float4 p [[position]]; float2 u; };"
"vertex V v(uint i [[vertex_id]]) { float2 q = float2((i << 1) & 2, i & 2); return { float4(q * 2 - 1, 0, 1), q }; }"
"fragment float4 mistura(V i [[stage_in]], texture2d<float> a [[texture(0)]], constant float4 &k [[buffer(0)]]) { uint2 p = uint2(i.p.xy); float4 c = a.read(uint2(p.y, p.x) % a.get_width()); return fract(c.gbra * 0.75 + k); }"
"fragment float4 grava(V i [[stage_in]], texture2d<float> a [[texture(0)]], device uint *b [[buffer(1)]]) { uint2 p = uint2(i.p.xy); float4 c = a.read(p); b[p.y * 256 + p.x] = uint(c.r * 255 + .5) * 7 + p.x; return c.bgra; }"
"fragment float4 le(V i [[stage_in]], const device uint *b [[buffer(1)]]) { uint2 p = uint2(i.p.xy); return float4(float(b[p.y * 256 + p.x] & 255) / 255, float(p.x & 255) / 255, float(p.y & 255) / 255, 1); }"
"kernel void calc(texture2d<float> a [[texture(0)]], texture2d<float, access::write> b [[texture(1)]], uint2 p [[thread_position_in_grid]]) { b.write(fract(a.read(uint2(255 - p.x, p.y)).brga + float4(3, 5, 7, 0) / 255), p); }"
"kernel void calcb(device uint *b [[buffer(0)]], texture2d<float> a [[texture(0)]], uint2 p [[thread_position_in_grid]]) { b[p.y * 256 + p.x] += uint(a.read(p).g * 255 + .5); }";
static uint32_t R; static uint32_t rnd(void) { R ^= R << 13; R ^= R >> 17; R ^= R << 5; return R; }
int main(int ac, char **av) { @autoreleasepool {
    const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) { puts(dlerror()); return 1; }
    int *forca = dlsym(RTLD_DEFAULT, "nvmtl_np_force"); if (forca) *forca = getenv("FORCA") != NULL;
    id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1;
    NSError *e = nil; id<MTLLibrary> l = [d newLibraryWithSource:src options:nil error:&e]; if (!l) { puts(e.description.UTF8String); return 1; }
    id<MTLRenderPipelineState> rp[3]; NSString *fn[3] = { @"mistura", @"grava", @"le" };
    for (int i = 0; i < 3; i++) { MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:fn[i]]; p.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; rp[i] = [d newRenderPipelineStateWithDescriptor:p error:&e]; if (!rp[i]) { puts(e.description.UTF8String); return 1; } }
    id<MTLComputePipelineState> cp[2] = { [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"calc"] error:&e], [d newComputePipelineStateWithFunction:[l newFunctionWithName:@"calcb"] error:&e] };
    id<MTLCommandQueue> q = [d newCommandQueue]; enum { N = 5 }; id<MTLTexture> t[N];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:256 height:256 mipmapped:NO]; td.storageMode = MTLStorageModePrivate;
    for (int i = 0; i < N; i++) { td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | (i < 2 ? MTLTextureUsageShaderWrite : 0); t[i] = [d newTextureWithDescriptor:td]; }
    id<MTLBuffer> b = [d newBufferWithLength:256 * 256 * 4 options:MTLResourceStorageModeShared], s = [d newBufferWithLength:256 * 256 * 4 * N options:MTLResourceStorageModeShared];
    const int sem = ac > 1 ? atoi(av[1]) : 40, ini = ac > 2 ? atoi(av[2]) : 1; uint64_t tudo = 1469598103934665603ull;
    for (int z = ini; z < ini + sem; z++) { @autoreleasepool { R = 2463534242u * (uint32_t)z + 77; memset(b.contents, z, b.length);
        id<MTLCommandBuffer> c = [q commandBuffer];
        for (int i = 0; i < N; i++) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new]; r.colorAttachments[0].texture = t[i]; r.colorAttachments[0].loadAction = MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore; r.colorAttachments[0].clearColor = MTLClearColorMake((z * 3 + i * 40) % 256 / 255., i / 5., z % 7 / 7., 1); [[c renderCommandEncoderWithDescriptor:r] endEncoding]; }
        for (int k = 0; k < 160; k++) { const uint32_t op = rnd() % 16; int a = rnd() % N, o = rnd() % N; if (a == o) o = (o + 1) % N;
            if (op < 11) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new]; r.colorAttachments[0].texture = t[o]; r.colorAttachments[0].storeAction = MTLStoreActionStore; const BOOL limpa = rnd() & 1; r.colorAttachments[0].loadAction = limpa ? MTLLoadActionClear : MTLLoadActionLoad; r.colorAttachments[0].clearColor = MTLClearColorMake(k / 160., .5, .25, 1);
                const BOOL parte = !(rnd() % 3); if (parte) { r.renderTargetWidth = 96; r.renderTargetHeight = 80; }
                id<MTLRenderCommandEncoder> x = [c renderCommandEncoderWithDescriptor:r]; const int f = op < 8 ? 0 : op < 9 ? 1 : 2; [x setRenderPipelineState:rp[f]]; float kk[4] = { k / 255.f, 2 / 255.f, 9 / 255.f, 0 };
                if (f < 2) [x setFragmentTexture:t[a] atIndex:0]; if (f) [x setFragmentBuffer:b offset:0 atIndex:1]; if (!f) [x setFragmentBytes:kk length:16 atIndex:0];
                if (rnd() & 1) [x setScissorRect:(MTLScissorRect){ rnd() % 40, rnd() % 40, 50, 40 }]; [x drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [x endEncoding];
            } else if (op < 14) { id<MTLComputeCommandEncoder> x = [c computeCommandEncoder]; const int f = op == 13; [x setComputePipelineState:cp[f]]; o = a == 0; [x setTexture:t[a] atIndex:0]; if (f) [x setBuffer:b offset:0 atIndex:0]; else [x setTexture:t[o] atIndex:1];
                [x dispatchThreads:MTLSizeMake(256, 256, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)]; [x endEncoding];
            } else { id<MTLBlitCommandEncoder> x = [c blitCommandEncoder]; [x copyFromTexture:t[a] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(rnd() % 64, rnd() % 64, 0) sourceSize:MTLSizeMake(128, 128, 1) toTexture:t[o] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(rnd() % 100, 30, 0)]; [x endEncoding]; }
            if (!(rnd() % 40)) { [c commit]; c = [q commandBuffer]; } }
        id<MTLBlitCommandEncoder> x = [c blitCommandEncoder]; for (int i = 0; i < N; i++) [x copyFromTexture:t[i] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(256, 256, 1) toBuffer:s destinationOffset:256 * 256 * 4 * i destinationBytesPerRow:1024 destinationBytesPerImage:0]; [x endEncoding]; [c commit]; [c waitUntilCompleted];
        if (c.error) { printf("semente %d: %s\n", z, c.error.description.UTF8String); return 1; }
        uint64_t h = 1469598103934665603ull; const uint32_t *w = s.contents, *wb = b.contents; for (int i = 0; i < 65536 * N; i++) h = (h ^ w[i]) * 1099511628211ull; for (int i = 0; i < 65536; i++) h = (h ^ wb[i]) * 1099511628211ull;
        if (getenv("CADA")) printf("semente %d %016llx\n", z, h); tudo = (tudo ^ h) * 1099511628211ull; } }
    printf("soma %016llx (%d sementes)\n", tudo, sem); } return 0; }
