// As copias por programa de calculo do plugin (plugin/xg_copy.h): bytes e tempo. Rodar com NVMTL_FAST_COPY=0 e =3 e comparar as somas.
//   clang -fobjc-arc -O2 -framework Metal -framework Foundation -framework IOSurface g15/medir/copia-rapida.m -o out/copia-rapida
//   . <xegfx-build>/out-dev/copia/env.sh; NVMTL_LINEAR_SHADOW=1 NVMTL_SCREEN_TILED=2 NVMTL_FAST_COPY=3 out/copia-rapida
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#include <dlfcn.h>
static id<MTLDevice> D; static id<MTLCommandQueue> Q; static int ruim;
static uint64_t soma(const uint8_t *p, size_t l, size_t w, size_t h) { uint64_t s = 1469598103934665603ull; for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) s = (s ^ p[y * l + x]) * 1099511628211ull; return s; }
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }
static double fim(id<MTLCommandBuffer> c) { [c commit]; [c waitUntilCompleted]; if (c.status != MTLCommandBufferStatusCompleted) { puts("ERRO"); exit(1); } return (c.GPUEndTime - c.GPUStartTime) * 1e6; }
static NSString *const S = @"#include <metal_stdlib>\nusing namespace metal; struct V{float4 p[[position]];}; vertex V v(uint i[[vertex_id]]){V o; o.p=float4(i==1?3:-1,i==2?3:-1,0,1); return o;}"
 "fragment float4 f(V i[[stage_in]],constant float&k[[buffer(0)]]){uint2 q=uint2(i.p.xy); uint n=(q.x*73856093u)^(q.y*19349663u)^uint(k*977); return float4(n&255,(n>>8)&255,(n>>16)&255,(n>>24)&255)/255;}";
int main(void) { @autoreleasepool { const char *pl = getenv("PLUGIN"); if (pl && !dlopen(pl, RTLD_NOW | RTLD_GLOBAL)) return puts(dlerror()), 1;
    for (id<MTLDevice> d in MTLCopyAllDevices()) if ([d.name containsString:@"Intel"]) D = d; if (!D) return puts("sem Intel"), 1; Q = [D newCommandQueue]; NSError *er = nil;
    // buffers: tamanhos e posicoes, com uma borda de cada lado que nao pode mudar
    const struct { size_t n, so, dof; } T[] = { {4096,0,0},{4100,0,0},{4108,16,32},{4096,4,0},{5000,16,16},{4099,0,0},{65536,256,0},{1048576+12,48,16},{(33<<20)+4,16,0},{64<<20,0,0},{100,0,0} };
    for (int k = 0; k < 11; k++) for (int modo = 0; modo < 2; modo++) { const size_t n = T[k].n, so = T[k].so, dof = T[k].dof, z = n + 512; const MTLResourceOptions o = MTLResourceStorageModeShared;
        id<MTLBuffer> a = [D newBufferWithLength:z options:o], b = modo ? a : [D newBufferWithLength:z options:o]; if (modo && k != 6) continue;   // modo 1: o mesmo buffer, sobreposto
        uint8_t *p = a.contents, *q = b.contents; uint32_t s = 12345; for (size_t i = 0; i < z; i++) { s = s * 1664525 + 1013904223; p[i] = s >> 24; } if (!modo) memset(q, 0xA5, z); NSData *ant = [NSData dataWithBytes:p length:z];
        id<MTLCommandBuffer> c = [Q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e copyFromBuffer:a sourceOffset:modo ? 0 : so toBuffer:b destinationOffset:modo ? 131072 % (z - n) : dof size:n]; [e endEncoding]; fim(c); if (modo) continue;
        int ok = !memcmp(q + dof, (const uint8_t *)ant.bytes + so, n); for (size_t i = 0; i < z; i++) if ((i < dof || i >= dof + n) && q[i] != 0xA5) { ok = 0; break; }
        printf("buffer %9zu B de +%zu para +%zu: %s\n", n, so, dof, ok ? "certo" : "ERRADO"); ruim |= !ok; }
    for (size_t n = 4096; n <= 64 << 20; n *= 4) { id<MTLBuffer> a = [D newBufferWithLength:n options:MTLResourceStorageModePrivate], b = [D newBufferWithLength:n options:MTLResourceStorageModePrivate]; const int r = n < 1 << 20 ? 32 : 4; double t[12];
        for (int i = 0; i < 12; i++) @autoreleasepool { id<MTLCommandBuffer> c = [Q commandBuffer]; for (int j = 0; j < r; j++) { id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:n]; [e endEncoding]; } t[i] = fim(c) / r; }
        qsort(t, 12, 8, cmp); printf("TEMPO buffer %6zu KB %9.1f us %5.1f GB/s\n", n >> 10, t[3], n / t[3] / 1e3); }
    // copias pedidas pelo app: imagem comum para janela e para buffer, com origem e destino quaisquer
    const struct { int sx, sy, dx, dy, w, h; } C[] = { {0,0,0,0,1003,701}, {5,3,0,0,900,600}, {0,0,7,9,801,500}, {13,21,6,2,333,222}, {1,1,2,2,1001,699}, {8,0,3,0,200,200}, {0,0,0,0,40,30} };
    const struct { MTLPixelFormat f; unsigned c; } G[] = { {MTLPixelFormatBGRA8Unorm,'BGRA'},{MTLPixelFormatRGBA8Unorm,'RGBA'},{MTLPixelFormatBGR10A2Unorm,'l10r'},{MTLPixelFormatRGB10A2Unorm,'l10r'},{MTLPixelFormatBGRA8Unorm_sRGB,'BGRA'},{MTLPixelFormatR32Float,'L00f'} };
    for (int f = 0; f < 6; f++) { const int W = 1003, H = 701; MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:G[f].f width:W height:H mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; d.storageMode = MTLStorageModePrivate;
        id<MTLTexture> a = [D newTextureWithDescriptor:d]; id<MTLBuffer> b = [D newBufferWithLength:W * 4 * H options:MTLResourceStorageModeShared]; uint32_t *o = b.contents; for (int i = 0; i < W * H; i++) o[i] = f == 5 ? 0x3f000000u + (uint32_t)i : (uint32_t)i * 2654435761u;
        id<MTLCommandBuffer> c = [Q commandBuffer]; id<MTLBlitCommandEncoder> e = [c blitCommandEncoder]; [e copyFromBuffer:b sourceOffset:0 sourceBytesPerRow:W * 4 sourceBytesPerImage:W * 4 * H sourceSize:MTLSizeMake(W, H, 1) toTexture:a destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)]; [e endEncoding]; fim(c); int erros = 0;
        for (int k = 0; k < 7; k++) for (int alvo = 0; alvo < 3; alvo++) @autoreleasepool { const int w = C[k].w, h = C[k].h, sx = C[k].sx, sy = C[k].sy, dx = alvo ? 0 : C[k].dx, dy = alvo ? 0 : C[k].dy;
            IOSurfaceRef s = alvo ? NULL : IOSurfaceCreate((__bridge CFDictionaryRef)@{ @"IOSurfaceWidth": @(W), @"IOSurfaceHeight": @(H), @"IOSurfaceBytesPerElement": @4, @"IOSurfacePixelFormat": @(G[f].c) }); d.storageMode = MTLStorageModeManaged; id<MTLTexture> j = alvo ? nil : [D newTextureWithDescriptor:d iosurface:s plane:0];
            const size_t row = alvo == 1 ? (size_t)(w * 4 + 63) & ~63 : w * 4, off = alvo == 1 ? 256 : 16; id<MTLBuffer> z = alvo ? [D newBufferWithLength:row * h + 512 options:MTLResourceStorageModeShared] : nil;
            size_t l = row; uint8_t *p; if (alvo) { p = z.contents; memset(p, 0x5A, row * h + 512); p += off; } else { IOSurfaceLock(s, 0, 0); p = IOSurfaceGetBaseAddress(s); l = IOSurfaceGetBytesPerRow(s); memset(p, 0x5A, l * H); IOSurfaceUnlock(s, 0, 0); }
            c = [Q commandBuffer]; e = [c blitCommandEncoder]; if (alvo) [e copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(sx, sy, 0) sourceSize:MTLSizeMake(w, h, 1) toBuffer:z destinationOffset:off destinationBytesPerRow:row destinationBytesPerImage:row * h];
            else [e copyFromTexture:a sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(sx, sy, 0) sourceSize:MTLSizeMake(w, h, 1) toTexture:j destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(dx, dy, 0)]; [e endEncoding]; fim(c); if (s) IOSurfaceLock(s, kIOSurfaceLockReadOnly, 0);
            const int vw = alvo ? (int)(row / 4) : W, vh = alvo ? h : H; int mau = 0; for (int y = 0; y < vh; y++) for (int x = 0; x < vw; x++) { const int dentro = x >= dx && x < dx + w && y >= dy && y < dy + h; mau += *(uint32_t *)(p + y * l + x * 4) != (dentro ? o[(y - dy + sy) * W + x - dx + sx] : 0x5A5A5A5Au); }
            if (alvo) for (int i = 0; i < 128; i++) { const uint8_t *q = z.contents; mau += (size_t)i < off && q[i] != 0x5A; mau += q[off + row * h + i] != 0x5A; }
            if (mau) printf("  formato %lu caso %d alvo %d: %d errados\n", (unsigned long)G[f].f, k, alvo, mau); erros += mau; if (s) { IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, 0); CFRelease(s); } }
        printf("copias do app, formato %lu: %s\n", (unsigned long)G[f].f, erros ? "ERRADO" : "certo"); ruim |= erros != 0; }
    // janelas: uma passada que limpa (LINEAR_SHADOW) e varias com recorte (SCREEN_TILED), por formato e tamanho
    id<MTLLibrary> l = [D newLibraryWithSource:S options:nil error:&er]; if (!l) return puts(er.description.UTF8String), 1;
    const struct { MTLPixelFormat f; unsigned c; const char *n; } F[] = { {MTLPixelFormatBGRA8Unorm,'BGRA',"BGRA8"},{MTLPixelFormatRGBA8Unorm,'RGBA',"RGBA8"},{MTLPixelFormatBGR10A2Unorm,'l10r',"BGR10A2"},{MTLPixelFormatRGB10A2Unorm,'l10r',"RGB10A2"},{MTLPixelFormatBGRA8Unorm_sRGB,'BGRA',"BGRA8 sRGB"} };
    const int U[][2] = {{1920,1080},{1339,851},{1337,853},{641,403},{258,257}};
    for (int f = 0; f < 5; f++) { MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new]; pd.vertexFunction = [l newFunctionWithName:@"v"]; pd.fragmentFunction = [l newFunctionWithName:@"f"]; pd.colorAttachments[0].pixelFormat = F[f].f;
        id<MTLRenderPipelineState> R = [D newRenderPipelineStateWithDescriptor:pd error:&er]; if (!R) return puts(er.description.UTF8String), 1;
        for (int u = 0; u < 5; u++) for (int np = 1; np <= 5; np += 4) @autoreleasepool { const int w = U[u][0], h = U[u][1];
            IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)@{ @"IOSurfaceWidth": @(w), @"IOSurfaceHeight": @(h), @"IOSurfaceBytesPerElement": @4, @"IOSurfacePixelFormat": @(F[f].c) });
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:F[f].f width:w height:h mipmapped:NO]; d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; d.storageMode = MTLStorageModeManaged;
            id<MTLTexture> j = [D newTextureWithDescriptor:d iosurface:s plane:0]; double t[16]; uint64_t so = 0;
            for (int i = 0; i < 32; i++) @autoreleasepool { id<MTLCommandBuffer> c = [Q commandBuffer]; const int rep = i < 16 ? 1 : 4;   // 0 a 15: bytes; 16 a 31: tempo, 4 quadros por envio
                for (int v = 0; v < rep; v++) for (int p = 0; p < np; p++) { MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new]; r.colorAttachments[0].texture = j; r.colorAttachments[0].loadAction = p || np > 1 ? MTLLoadActionLoad : MTLLoadActionClear; r.colorAttachments[0].storeAction = MTLStoreActionStore; r.colorAttachments[0].clearColor = MTLClearColorMake(.2, .4, .6, 1);
                    id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:r]; [e setRenderPipelineState:R]; const float k = i * 7 + p; [e setFragmentBytes:&k length:4 atIndex:0];
                    const int x0 = p ? 13 + 31 * p : np > 1 ? 3 : 0, y0 = p ? 5 + 17 * p : np > 1 ? 2 : 0; [e setScissorRect:(MTLScissorRect){ x0, y0, w - x0 - (np > 1 ? 2 + p : 0), h - y0 - (np > 1 ? 1 + p : 0) }]; [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [e endEncoding]; }
                const double us = fim(c) / rep; if (i >= 16) { t[i - 16] = us; continue; } IOSurfaceLock(s, kIOSurfaceLockReadOnly, 0); so = so * 31 + soma(IOSurfaceGetBaseAddress(s), IOSurfaceGetBytesPerRow(s), w * 4, h); IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, 0); }
            qsort(t, 16, 8, cmp); printf("SOMA %-10s %4dx%-4d %d passada(s) %016llx\nTEMPO janela %-10s %4dx%-4d %d passada(s) %7.0f us\n", F[f].n, w, h, np, so, F[f].n, w, h, np, t[4]); CFRelease(s); } }
    puts(ruim ? "ERRADO" : "tudo certo"); return ruim; } }
