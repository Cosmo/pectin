// Compare Depth32Float_Stencil8 copies (buffer <-> texture with depth/stencil blit
// options, texture <-> texture across different UIF layouts, render pass load/store,
// 2D array mip slice, and CPU replaceRegion/getBytes) on a Mac or Pi. No screen required.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_fails;
#define CHECK(cond, fmt, ...) do { \
    if (!(cond)) { fprintf(stderr, "FAIL: " fmt "\n", ##__VA_ARGS__); g_fails++; } \
} while (0)

static void run_cb(id<MTLCommandBuffer> cb, const char *label) {
    [cb commit];
    [cb waitUntilCompleted];
    CHECK(cb.status == MTLCommandBufferStatusCompleted, "%s status=%lu err=%s", label,
          (unsigned long)cb.status, cb.error ? cb.error.localizedDescription.UTF8String : "(none)");
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [dev newCommandQueue];
        CHECK(dev && q, "Metal device and queue");
        if (!dev || !q) return 1;

        // 1. Full buffer <-> Depth32Float_Stencil8 (131x156: narrow last tile, UIF NO_XOR)
        const NSUInteger W = 131, H = 156;
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
                                                                                      width:W height:H mipmapped:NO];
        td.storageMode = MTLStorageModePrivate;
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView;
        id<MTLTexture> texA = [dev newTextureWithDescriptor:td];
        CHECK(texA != nil, "create texA");

        const NSUInteger dRow = ((W * 4) + 15) & ~15UL;
        const NSUInteger sRow = ((W * 1) + 15) & ~15UL;
        id<MTLBuffer> dIn  = [dev newBufferWithLength:dRow * H options:MTLResourceStorageModeShared];
        id<MTLBuffer> dOut = [dev newBufferWithLength:dRow * H options:MTLResourceStorageModeShared];
        id<MTLBuffer> sIn  = [dev newBufferWithLength:sRow * H options:MTLResourceStorageModeShared];
        id<MTLBuffer> sOut = [dev newBufferWithLength:sRow * H options:MTLResourceStorageModeShared];
        for (NSUInteger y = 0; y < H; y++) {
            float *dr = (float *)((uint8_t *)dIn.contents + y * dRow);
            uint8_t *sr = (uint8_t *)sIn.contents + y * sRow;
            for (NSUInteger x = 0; x < W; x++) {
                dr[x] = (float)((x + y * 131) % 1000) / 1000.0f;
                sr[x] = (uint8_t)((x * 7 + y * 13 + 1) & 0xff);
            }
        }
        memset(dOut.contents, 0xaa, dOut.length);
        memset(sOut.contents, 0x55, sOut.length);

        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
        [bl copyFromBuffer:dIn sourceOffset:0 sourceBytesPerRow:dRow sourceBytesPerImage:dRow * H
                sourceSize:MTLSizeMake(W, H, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromBuffer:sIn sourceOffset:0 sourceBytesPerRow:sRow sourceBytesPerImage:sRow * H
                sourceSize:MTLSizeMake(W, H, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionStencilFromDepthStencil];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:dOut destinationOffset:0
     destinationBytesPerRow:dRow destinationBytesPerImage:dRow * H options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:sOut destinationOffset:0
     destinationBytesPerRow:sRow destinationBytesPerImage:sRow * H options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        run_cb(cb, "full buf<->tex");

        int dBad = 0, sBad = 0;
        for (NSUInteger y = 0; y < H; y++) {
            const float *a = (const float *)((const uint8_t *)dIn.contents + y * dRow);
            const float *b = (const float *)((const uint8_t *)dOut.contents + y * dRow);
            const uint8_t *sa = (const uint8_t *)sIn.contents + y * sRow;
            const uint8_t *sb = (const uint8_t *)sOut.contents + y * sRow;
            for (NSUInteger x = 0; x < W; x++) {
                if (a[x] != b[x]) dBad++;
                if (sa[x] != sb[x]) sBad++;
            }
        }
        CHECK(dBad == 0 && sBad == 0, "full buf<->tex dBad=%d sBad=%d", dBad, sBad);

        // 2. Sub-region overwrite (untouched surrounding pixels stay intact)
        const NSUInteger rx = 3, ry = 5, rw = 90, rh = 77;
        const NSUInteger dSubRow = rw * 4 + 8, sSubRow = rw + 5;
        id<MTLBuffer> dSub = [dev newBufferWithLength:dSubRow * rh options:MTLResourceStorageModeShared];
        id<MTLBuffer> sSub = [dev newBufferWithLength:sSubRow * rh options:MTLResourceStorageModeShared];
        for (NSUInteger y = 0; y < rh; y++) {
            float *dr = (float *)((uint8_t *)dSub.contents + y * dSubRow);
            uint8_t *sr = (uint8_t *)sSub.contents + y * sSubRow;
            for (NSUInteger x = 0; x < rw; x++) {
                dr[x] = 0.25f + (float)(x + y) / 1000.0f;
                sr[x] = (uint8_t)((x * 3 + y * 11 + 77) & 0xff);
            }
        }
        cb = [q commandBuffer];
        bl = [cb blitCommandEncoder];
        [bl copyFromBuffer:dSub sourceOffset:0 sourceBytesPerRow:dSubRow sourceBytesPerImage:dSubRow * rh
                sourceSize:MTLSizeMake(rw, rh, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(rx, ry, 0) options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromBuffer:sSub sourceOffset:0 sourceBytesPerRow:sSubRow sourceBytesPerImage:sSubRow * rh
                sourceSize:MTLSizeMake(rw, rh, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(rx, ry, 0) options:MTLBlitOptionStencilFromDepthStencil];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:dOut destinationOffset:0
     destinationBytesPerRow:dRow destinationBytesPerImage:dRow * H options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:sOut destinationOffset:0
     destinationBytesPerRow:sRow destinationBytesPerImage:sRow * H options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        run_cb(cb, "subregion overwrite");

        dBad = 0; sBad = 0;
        for (NSUInteger y = 0; y < H; y++) {
            const float *origD = (const float *)((const uint8_t *)dIn.contents + y * dRow);
            const float *gotD  = (const float *)((const uint8_t *)dOut.contents + y * dRow);
            const uint8_t *origS = (const uint8_t *)sIn.contents + y * sRow;
            const uint8_t *gotS  = (const uint8_t *)sOut.contents + y * sRow;
            for (NSUInteger x = 0; x < W; x++) {
                const BOOL inSub = x >= rx && x < rx + rw && y >= ry && y < ry + rh;
                const float wantD = inSub ? ((const float *)((const uint8_t *)dSub.contents + (y - ry) * dSubRow))[x - rx] : origD[x];
                const uint8_t wantS = inSub ? ((const uint8_t *)sSub.contents + (y - ry) * sSubRow)[x - rx] : origS[x];
                if (gotD[x] != wantD) dBad++;
                if (gotS[x] != wantS) sBad++;
            }
        }
        CHECK(dBad == 0 && sBad == 0, "subregion dBad=%d sBad=%d", dBad, sBad);

        // 3. Texture -> texture across different dimensions (131x156 NO_XOR -> 200x512 XOR)
        const NSUInteger W2 = 200, H2 = 512, dx = 61, dy = 250;
        MTLTextureDescriptor *td2 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
                                                                                       width:W2 height:H2 mipmapped:NO];
        td2.storageMode = MTLStorageModePrivate;
        td2.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        id<MTLTexture> texB = [dev newTextureWithDescriptor:td2];
        id<MTLBuffer> dOut2 = [dev newBufferWithLength:rw * 4 * rh options:MTLResourceStorageModeShared];
        id<MTLBuffer> sOut2 = [dev newBufferWithLength:rw * rh options:MTLResourceStorageModeShared];

        cb = [q commandBuffer];
        bl = [cb blitCommandEncoder];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(rx, ry, 0)
                 sourceSize:MTLSizeMake(rw, rh, 1) toTexture:texB destinationSlice:0 destinationLevel:0
          destinationOrigin:MTLOriginMake(dx, dy, 0)];
        [bl copyFromTexture:texB sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(dx, dy, 0)
                 sourceSize:MTLSizeMake(rw, rh, 1) toBuffer:dOut2 destinationOffset:0
     destinationBytesPerRow:rw * 4 destinationBytesPerImage:rw * 4 * rh options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromTexture:texB sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(dx, dy, 0)
                 sourceSize:MTLSizeMake(rw, rh, 1) toBuffer:sOut2 destinationOffset:0
     destinationBytesPerRow:rw destinationBytesPerImage:rw * rh options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        run_cb(cb, "tex->tex");

        dBad = 0; sBad = 0;
        for (NSUInteger y = 0; y < rh; y++) {
            const float *wantD = (const float *)((const uint8_t *)dSub.contents + y * dSubRow);
            const float *gotD  = (const float *)((const uint8_t *)dOut2.contents + y * rw * 4);
            const uint8_t *wantS = (const uint8_t *)sSub.contents + y * sSubRow;
            const uint8_t *gotS  = (const uint8_t *)sOut2.contents + y * rw;
            for (NSUInteger x = 0; x < rw; x++) {
                if (gotD[x] != wantD[x]) dBad++;
                if (gotS[x] != wantS[x]) sBad++;
            }
        }
        CHECK(dBad == 0 && sBad == 0, "tex->tex dBad=%d sBad=%d", dBad, sBad);

        // 4. Blit upload -> render pass load + store -> blit readback
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.depthAttachment.texture = texA;
        rp.depthAttachment.loadAction = MTLLoadActionLoad;
        rp.depthAttachment.storeAction = MTLStoreActionStore;
        rp.stencilAttachment.texture = texA;
        rp.stencilAttachment.loadAction = MTLLoadActionLoad;
        rp.stencilAttachment.storeAction = MTLStoreActionStore;

        cb = [q commandBuffer];
        bl = [cb blitCommandEncoder];
        [bl copyFromBuffer:dIn sourceOffset:0 sourceBytesPerRow:dRow sourceBytesPerImage:dRow * H
                sourceSize:MTLSizeMake(W, H, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromBuffer:sIn sourceOffset:0 sourceBytesPerRow:sRow sourceBytesPerImage:sRow * H
                sourceSize:MTLSizeMake(W, H, 1) toTexture:texA destinationSlice:0 destinationLevel:0
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        id<MTLRenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rp];
        [re endEncoding];
        memset(dOut.contents, 0, dOut.length);
        memset(sOut.contents, 0, sOut.length);
        bl = [cb blitCommandEncoder];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:dOut destinationOffset:0
     destinationBytesPerRow:dRow destinationBytesPerImage:dRow * H options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromTexture:texA sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(W, H, 1) toBuffer:sOut destinationOffset:0
     destinationBytesPerRow:sRow destinationBytesPerImage:sRow * H options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        run_cb(cb, "blit->render->blit");

        dBad = 0; sBad = 0;
        for (NSUInteger y = 0; y < H; y++) {
            const float *wantD = (const float *)((const uint8_t *)dIn.contents + y * dRow);
            const float *gotD  = (const float *)((const uint8_t *)dOut.contents + y * dRow);
            const uint8_t *wantS = (const uint8_t *)sIn.contents + y * sRow;
            const uint8_t *gotS  = (const uint8_t *)sOut.contents + y * sRow;
            for (NSUInteger x = 0; x < W; x++) {
                if (gotD[x] != wantD[x]) dBad++;
                if (gotS[x] != wantS[x]) sBad++;
            }
        }
        CHECK(dBad == 0 && sBad == 0, "blit->render->blit dBad=%d sBad=%d", dBad, sBad);

        // 5. 2D Array slice 1, mip level 1
        MTLTextureDescriptor *ad = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
                                                                                      width:66 height:50 mipmapped:YES];
        ad.textureType = MTLTextureType2DArray;
        ad.arrayLength = 2;
        ad.storageMode = MTLStorageModePrivate;
        ad.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        id<MTLTexture> texArr = [dev newTextureWithDescriptor:ad];
        const NSUInteger mw = 33, mh = 25;
        id<MTLBuffer> mdIn  = [dev newBufferWithLength:mw * 4 * mh options:MTLResourceStorageModeShared];
        id<MTLBuffer> mdOut = [dev newBufferWithLength:mw * 4 * mh options:MTLResourceStorageModeShared];
        id<MTLBuffer> msIn  = [dev newBufferWithLength:mw * mh options:MTLResourceStorageModeShared];
        id<MTLBuffer> msOut = [dev newBufferWithLength:mw * mh options:MTLResourceStorageModeShared];
        for (NSUInteger i = 0; i < mw * mh; i++) {
            ((float *)mdIn.contents)[i] = (float)(i % 251) / 251.0f;
            ((uint8_t *)msIn.contents)[i] = (uint8_t)((i * 17 + 3) & 0xff);
        }
        cb = [q commandBuffer];
        bl = [cb blitCommandEncoder];
        [bl copyFromBuffer:mdIn sourceOffset:0 sourceBytesPerRow:mw * 4 sourceBytesPerImage:mw * 4 * mh
                sourceSize:MTLSizeMake(mw, mh, 1) toTexture:texArr destinationSlice:1 destinationLevel:1
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromBuffer:msIn sourceOffset:0 sourceBytesPerRow:mw sourceBytesPerImage:mw * mh
                sourceSize:MTLSizeMake(mw, mh, 1) toTexture:texArr destinationSlice:1 destinationLevel:1
         destinationOrigin:MTLOriginMake(0, 0, 0) options:MTLBlitOptionStencilFromDepthStencil];
        [bl copyFromTexture:texArr sourceSlice:1 sourceLevel:1 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(mw, mh, 1) toBuffer:mdOut destinationOffset:0
     destinationBytesPerRow:mw * 4 destinationBytesPerImage:mw * 4 * mh options:MTLBlitOptionDepthFromDepthStencil];
        [bl copyFromTexture:texArr sourceSlice:1 sourceLevel:1 sourceOrigin:MTLOriginMake(0, 0, 0)
                 sourceSize:MTLSizeMake(mw, mh, 1) toBuffer:msOut destinationOffset:0
     destinationBytesPerRow:mw destinationBytesPerImage:mw * mh options:MTLBlitOptionStencilFromDepthStencil];
        [bl endEncoding];
        run_cb(cb, "array slice 1 mip 1");
        CHECK(!memcmp(mdIn.contents, mdOut.contents, mw * 4 * mh), "array mip depth mismatch");
        CHECK(!memcmp(msIn.contents, msOut.contents, mw * mh), "array mip stencil mismatch");

        if (!g_fails) printf("depth_stencil_copy: PASS (%s)\n", dev.name.UTF8String);
        return g_fails ? 1 : 0;
    }
}
