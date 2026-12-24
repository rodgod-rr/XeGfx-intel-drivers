// Limpar, desenhar e resolver alvos com 4 amostras, em formatos de 8 a 64 bits, e trocar o alvo sem trocar o shader: confere cada pixel resolvido.
// O manual (TGL PRM vol 14) diz que o clear rapido com varias amostras e 8 ou 16 bits por amostra pode travar a GPU; o Mesa nao olha isso.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation g15/medir/amostras.m -o out/amostras
//   NVMTL_PROCESS_ENV=1 [PLUGIN=... NVMTL_ICD_LIB=...] out/amostras
#import <Metal/Metal.h>
#include <dlfcn.h>
static NSString *const SRC = @"#include <metal_stdlib>\nusing namespace metal; struct V{float4 p[[position]];};"
 "vertex V v(uint i[[vertex_id]],constant float4*r[[buffer(0)]]){V o; float2 c=float2(i&1,i>>1); o.p=float4(mix(r[0].xy,r[0].zw,c),0,1); return o;}"
 "struct O{float4 a[[color(0)]]; float4 b[[color(1)]];}; fragment float4 f(constant float4&c[[buffer(0)]]){return c;} fragment O f2(constant float4&c[[buffer(0)]]){O o; o.a=c; o.b=1-c; return o;}";
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
    id<MTLDevice> D = nil; for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1;
    id<MTLCommandQueue> Q = [D newCommandQueue]; NSError *er = nil; id<MTLLibrary> l = [D newLibraryWithSource:SRC options:nil error:&er]; if (!l) return puts(er.description.UTF8String), 1;
    const struct { MTLPixelFormat f; int b, n; const char *s; } F[] = { {MTLPixelFormatR8Unorm,1,1,"R8"}, {MTLPixelFormatRG8Unorm,2,2,"RG8"}, {MTLPixelFormatR16Unorm,2,1,"R16"}, {MTLPixelFormatR16Float,2,1,"R16F"},
        {MTLPixelFormatB5G6R5Unorm,2,3,"B5G6R5"}, {MTLPixelFormatRGBA8Unorm,4,4,"RGBA8"}, {MTLPixelFormatRG16Float,4,2,"RG16F"}, {MTLPixelFormatRGBA16Float,8,4,"RGBA16F"} };
    const int T[][2] = {{16,16},{67,53},{640,400},{1921,1081}}; int ruim = 0, feitos = 0;
    for (int k = 0; k < 8; k++) for (int t = 0; t < 4; t++) for (int dois = 0; dois < 2; dois++) @autoreleasepool { const int w = T[t][0], h = T[t][1];
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:F[k].f width:w height:h mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; d.storageMode = MTLStorageModePrivate;
        id<MTLTexture> r[4], m[4]; for (int i = 0; i < 4; i++) r[i] = [D newTextureWithDescriptor:d]; d.textureType = MTLTextureType2DMultisample; d.sampleCount = 4; for (int i = 0; i < 4; i++) m[i] = [D newTextureWithDescriptor:d];
        if (!m[0]) { printf("%s sem 4 amostras\n", F[k].s); continue; }
        MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [l newFunctionWithName:@"v"]; pd.fragmentFunction = [l newFunctionWithName:dois ? @"f2" : @"f"]; pd.rasterSampleCount = 4;
        for (int i = 0; i <= dois; i++) pd.colorAttachments[i].pixelFormat = F[k].f; id<MTLRenderPipelineState> P = [D newRenderPipelineStateWithDescriptor:pd error:&er]; if (!P) return puts(er.description.UTF8String), 1;
        const int bpr = (w * F[k].b + 255) & ~255; id<MTLBuffer> o = [D newBufferWithLength:bpr * h * 4 options:MTLResourceStorageModeShared]; id<MTLCommandBuffer> cb = [Q commandBuffer];
        // duas passadas seguidas com o mesmo shader e alvos diferentes: limpa de branco, desenha preto na metade esquerda (a da direita fica branca)
        for (int p = 0; p < 2; p++) { MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor new]; for (int i = 0; i <= dois; i++) { rp.colorAttachments[i].texture = m[p * 2 + i]; rp.colorAttachments[i].resolveTexture = r[p * 2 + i];
                rp.colorAttachments[i].loadAction = MTLLoadActionClear; rp.colorAttachments[i].storeAction = MTLStoreActionMultisampleResolve; rp.colorAttachments[i].clearColor = i ? MTLClearColorMake(0, 0, 0, 0) : MTLClearColorMake(1, 1, 1, 1); }
            id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp]; [e setRenderPipelineState:P]; const float q[4] = {-1, -1, 0, 1}, c[4] = {p, p, p, p}; [e setVertexBytes:q length:16 atIndex:0]; [e setFragmentBytes:c length:16 atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [e endEncoding]; }
        id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder]; for (int i = 0; i < 4; i++) if (dois || !(i & 1)) [b copyFromTexture:r[i] sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1) toBuffer:o destinationOffset:i * bpr * h destinationBytesPerRow:bpr destinationBytesPerImage:bpr * h]; [b endEncoding];
        [cb commit]; [cb waitUntilCompleted]; if (cb.status != MTLCommandBufferStatusCompleted) return printf("%s %dx%d ERRO %s\n", F[k].s, w, h, cb.error.description.UTF8String), 1;
        const BOOL fl = F[k].f == MTLPixelFormatR16Float || F[k].f == MTLPixelFormatRG16Float || F[k].f == MTLPixelFormatRGBA16Float; int mal = 0;
        for (int i = 0; i < 4; i++) if (dois || !(i & 1)) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { if (abs(2 * x + 1 - w) <= 2) continue;   // a coluna do meio mistura
            const int p = i >> 1, um = i & 1, esq = x < w / 2, v = esq ? (um ? !p : p) : !um; const uint8_t *px = (uint8_t *)o.contents + i * bpr * h + y * bpr + x * F[k].b;
            for (int z = 0; z < F[k].b; z++) { const int q = fl ? (v ? (z & 1 ? 0x3c : 0) : 0) : v ? 0xff : 0; if (px[z] != q) { mal++; break; } } }
        feitos++; if (mal) { ruim++; printf("%s %dx%d alvos %d: %d pixels errados\n", F[k].s, w, h, dois + 1, mal); } }
    printf("%d casos, %d com erro\n", feitos, ruim); return ruim != 0; } }
