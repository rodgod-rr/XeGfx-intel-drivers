// As tabelas que comecam pequenas (NVMTL_SMALL_START=1) crescem sem errar? Forca o crescimento e confere cada pixel e cada byte.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/cresce.m -o out/cresce
//   DYLD_INSERT_LIBRARIES=out/usa-plugin.dylib PLUGIN=<binario> NVMTL_PROCESS_ENV=1 NVMTL_NO_FBFETCH=1 NVMTL_SMALL_START=0|1 out/cresce      (saida igual nos dois, erros 0)
#import <Metal/Metal.h>
enum { L = 128, N = L * L };   // um desenho por pixel, cada um com textura e buffer proprios
int main(void) { @autoreleasepool { NSError *e = nil; id<MTLDevice> d = nil; for (id<MTLDevice> x in MTLCopyAllDevices()) if ([x.name containsString:@"Intel"]) d = x; if (!d) return 1;
    long erros = 0; id<MTLCommandQueue> q = [d newCommandQueue];
    // 1) buffers novos: zerados, sem dividir memoria, de 256 B a 3,9 MB (o maior nao cabe no primeiro bloco)
    NSMutableArray *bs = [NSMutableArray new]; const size_t tam[] = { 256, 4096, 65536, 1 << 20, 3900000 };
    for (int i = 0; i < 900; i++) { const size_t n = i < 6 ? tam[4 - i % 5] : tam[i % 3 + (i % 97 == 0) * 2]; id<MTLBuffer> b = [d newBufferWithLength:n options:0]; if (!b) { erros++; continue; }
        const uint8_t *p = b.contents; for (size_t k = 0; k < n; k += 61) erros += p[k] != 0; memset(b.contents, i % 251 + 1, n); [bs addObject:b]; }
    for (int i = 0; i < (int)bs.count; i++) { id<MTLBuffer> b = bs[i]; const uint8_t *p = b.contents; for (size_t k = 0; k < b.length; k += 61) erros += p[k] != i % 251 + 1; }
    printf("buffers %lu, erros %ld\n", bs.count, erros);
    // 2) um envio com um conjunto por desenho
    id<MTLLibrary> l = [d newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal; struct V { float4 p [[position]]; }; vertex V v(uint i [[vertex_id]], constant float2 &o [[buffer(0)]]) { float2 c = float2(i & 1, i >> 1); V r; r.p = float4((o + c) * 2 / 128 - 1, 0, 1); r.p.y = -r.p.y; return r; }"
        "fragment float4 f(V i [[stage_in]], texture2d<float> t [[texture(0)]], constant float &b [[buffer(0)]]) { float4 c = t.read(uint2(0)); return float4(c.r, c.g, b, 1); }" options:nil error:&e]; if (!l) { puts(e.description.UTF8String); return 1; }
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new]; p.vertexFunction = [l newFunctionWithName:@"v"]; p.fragmentFunction = [l newFunctionWithName:@"f"]; p.colorAttachments[0].pixelFormat = 70; id<MTLRenderPipelineState> r = [d newRenderPipelineStateWithDescriptor:p error:&e];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70 width:L height:L mipmapped:NO]; td.usage = 5; td.storageMode = 0; id<MTLTexture> alvo = [d newTextureWithDescriptor:td];
    MTLTextureDescriptor *pd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70 width:1 height:1 mipmapped:NO]; pd.storageMode = 0; NSMutableArray *ts = [NSMutableArray new];
    for (int i = 0; i < 3000; i++) { id<MTLTexture> t = [d newTextureWithDescriptor:pd]; uint8_t c[4] = { i & 255, i >> 8, 0, 255 }; [t replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:c bytesPerRow:4]; [ts addObject:t]; }
    for (int volta = 0; volta < 3; volta++) { id<MTLCommandBuffer> cb = [q commandBuffer]; MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor]; rp.colorAttachments[0].texture = alvo; rp.colorAttachments[0].loadAction = 2; rp.colorAttachments[0].storeAction = 1;
        id<MTLRenderCommandEncoder> en = [cb renderCommandEncoderWithDescriptor:rp]; [en setRenderPipelineState:r];
        for (int i = 0; i < N; i++) { float o[2] = { i % L, i / L }, b = ((i * 7 + volta) & 255) / 255.f; [en setVertexBytes:o length:8 atIndex:0]; [en setFragmentBytes:&b length:4 atIndex:0]; [en setFragmentTexture:ts[(i + volta) % 3000] atIndex:0]; [en drawPrimitives:4 vertexStart:0 vertexCount:4]; }
        [en endEncoding]; [cb commit]; [cb waitUntilCompleted]; static uint8_t px[N * 4]; [alvo getBytes:px bytesPerRow:L * 4 fromRegion:MTLRegionMake2D(0, 0, L, L) mipmapLevel:0]; long m = 0;
        for (int i = 0; i < N; i++) { const int t = (i + volta) % 3000; m += px[i * 4] != (t & 255) || px[i * 4 + 1] != t >> 8 || px[i * 4 + 2] != ((i * 7 + volta) & 255) || px[i * 4 + 3] != 255; } erros += m; printf("volta %d: %d desenhos, pixels errados %ld, estado %ld\n", volta, N, m, (long)cb.status); }
    printf("ERROS %ld\n", erros); return erros != 0; } }
