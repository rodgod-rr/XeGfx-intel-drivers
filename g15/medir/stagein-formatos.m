// Compute stage-in: each 8- and 16-bit MTLAttributeFormat read by the GPU against the same value worked out on the CPU, then
// SceneKit's four wrap-deformer kernels with the layout SceneKit gives them. PLUGIN=<binary> loads a plugin of your own.
#import <Metal/Metal.h>
#import <dlfcn.h>
static id<MTLComputePipelineState> build(id<MTLDevice> d, id<MTLFunction> f, void (^set)(MTLStageInputOutputDescriptor *), NSError **e) {
    MTLComputePipelineDescriptor *p = [MTLComputePipelineDescriptor new]; p.computeFunction = f; MTLStageInputOutputDescriptor *s = [MTLStageInputOutputDescriptor stageInputOutputDescriptor]; set(s); p.stageInputDescriptor = s;
    return [d newComputePipelineStateWithDescriptor:p options:0 reflection:nil error:e]; }
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW)) { puts(dlerror()); return 1; }
    id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; NSError *e = nil; if (!d) { puts("no Intel GPU"); return 1; }
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n#define K(n,t,o) struct A##n{t v[[attribute(0)]];}; kernel void n(A##n a[[stage_in]],device o*p[[buffer(0)]],uint i[[thread_position_in_grid]]){p[i]=o(a.v);}\nK(f4,float4,float4) K(u4,uint4,uint4) K(i4,int4,int4) K(us3,ushort3,uint3) K(us4,ushort4,uint4) K(s4,short4,int4)";
    id<MTLLibrary> l = [d newLibraryWithSource:src options:nil error:&e]; if (!l) { puts(e.description.UTF8String); return 1; }
    enum { N = 64 }; id<MTLCommandQueue> q = [d newCommandQueue]; int good = 0, all = 0;
    for (int f = 1; f <= 52; f++) { if (f > 24 && f < 45) continue;
        int bits = f <= 12 || (f >= 45 && f <= 48) ? 8 : 16, cnt = f <= 24 ? 2 + (f - 1) % 3 : 1, kind = f <= 24 ? ((f - 1) % 12) / 3 : (f - 45) % 4, sg = kind & 1, nm = kind >> 1, size = bits / 8 * cnt;
        for (int pad = 0; pad < 2; pad++) { int off = pad ? bits / 8 : 0, stride = size + 2 * off;      // tight, then shifted by one component
            NSArray *names = nm ? @[@"f4"] : sg ? @[@"i4", @"s4"] : @[@"u4", @"us4"];
            for (NSString *k in names) { all++; id<MTLComputePipelineState> ps = build(d, [l newFunctionWithName:k], ^(MTLStageInputOutputDescriptor *s) { s.attributes[0].format = f; s.attributes[0].bufferIndex = 1; s.attributes[0].offset = off; s.layouts[1].stride = stride; s.layouts[1].stepFunction = MTLStepFunctionThreadPositionInGridX; }, &e);
                if (!ps) { printf("format %d %s stride %d: REFUSED %s\n", f, k.UTF8String, stride, e.localizedDescription.UTF8String); continue; }
                id<MTLBuffer> in = [d newBufferWithLength:(N * stride + 7) & ~3 options:0], o = [d newBufferWithLength:N * 16 options:0]; uint8_t *b = in.contents; for (int i = 0; i < N * stride; i++) b[i] = (i * 167 + 128 + i / 7) & 255;
                id<MTLCommandBuffer> cb = [q commandBuffer]; id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder]; [c setComputePipelineState:ps]; [c setBuffer:o offset:0 atIndex:0]; [c setBuffer:in offset:0 atIndex:1]; [c setStageInRegion:MTLRegionMake1D(0, N)]; [c dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)]; [c endEncoding]; [cb commit]; [cb waitUntilCompleted];
                int bad = 0; for (int i = 0; i < N; i++) for (int j = 0; j < 4; j++) { double want = j == 3; if (j < cnt) { uint8_t *a = b + i * stride + off + j * bits / 8; int v = bits == 8 ? (sg ? *(int8_t *)a : *a) : (sg ? *(int16_t *)a : *(uint16_t *)a); double m = (1 << (bits - sg)) - 1; want = nm ? fmax(v / m, -1) : v; }
                    double got = nm ? ((float *)o.contents)[4 * i + j] : sg ? (double)((int *)o.contents)[4 * i + j] : (double)((uint32_t *)o.contents)[4 * i + j]; if (fabs(got - want) > (nm ? 1e-6 : 0)) { if (!bad++) printf("format %d %s stride %d: [%d].%d got %g want %g\n", f, k.UTF8String, stride, i, j, got, want); } }
                good += !bad; } } }
    printf("formats: %d of %d right\n", good, all);
    l = [d newLibraryWithURL:[NSURL fileURLWithPath:@"/System/Library/Frameworks/SceneKit.framework/Versions/A/Resources/default.metallib"] error:&e];
    for (NSString *n in @[@"deformer_wrap_absolute", @"deformer_wrap_relative", @"deformer_wrap_legacy_absolute", @"deformer_wrap_legacy_relative"]) for (int wide = 0; wide < 2; wide++) { BOOL legacy = [n containsString:@"legacy"], rel = [n containsString:@"relative"]; e = nil;
        id<MTLComputePipelineState> ps = build(d, [l newFunctionWithName:n], ^(MTLStageInputOutputDescriptor *s) { void (^a)(int, int, int, int, int) = ^(int i, int f, int off, int b, int st) { s.attributes[i].format = f; s.attributes[i].offset = off; s.attributes[i].bufferIndex = b; s.layouts[b].stride = st; s.layouts[b].stepFunction = MTLStepFunctionThreadPositionInGridX; };
            a(6, wide ? 38 : 14, 0, 3, wide ? 12 : 6); a(7, 19, 0, 4, 4); if (legacy) { if (rel) for (int i = 0; i < 3; i++) a(11 + i, 31, 16 * i, 6, 48); else a(9, 30, 0, 6, 12); } }, &e);
        printf("%s, %s indices: %s\n", n.UTF8String, wide ? "uint3" : "ushort3", ps ? [NSString stringWithFormat:@"ok, width %lu", ps.threadExecutionWidth].UTF8String : e.localizedDescription.UTF8String); } } }
