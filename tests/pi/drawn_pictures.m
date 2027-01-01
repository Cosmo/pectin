// A pass can end before the GPU has drawn it. Every way to use its picture has to wait for it, and to see the new
// picture instead of older memory. Each round draws other values. No screen required.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <sys/mman.h>

enum { N = 256, ROUNDS = 12, MANY = 150 };

static NSString *source = @"#include <metal_stdlib>\nusing namespace metal;\n"
"struct V { float4 at [[position]]; };\n"
"static float4 px(uint2 p, uint k) { return float4((p.x + 3 * p.y + 7 * k) & 255, (p.x ^ p.y ^ k) & 255, k & 255, 255) / 255; }\n"
"static float slow(float2 p, int n) { float a = p.x; for (int i = 0; i < n; ++i) a = sin(a + p.y); return a > 2 ? 1 : 0; }\n"
"vertex V full(uint i [[vertex_id]]) { return { float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0.25, 1) }; }\n"
"vertex V strip(uint i [[vertex_id]], device const float4 *v [[buffer(0)]]) { return { v[i] }; }\n"
"fragment float4 draw(V v [[stage_in]], constant uint &k [[buffer(0)]]) { return px(uint2(v.at.xy), k) + slow(v.at.xy, 40); }\n"
"struct Three { float4 a [[color(0)]], b [[color(1)]], c [[color(2)]]; };\n"
"fragment Three draw3(V v [[stage_in]], constant uint &k [[buffer(0)]]) {\n"
" uint2 p = uint2(v.at.xy); return { px(p, k) + slow(v.at.xy, 40), px(p, k + 1), px(p, k + 2) }; }\n"
"fragment float4 same(V v [[stage_in]], texture2d<float> t [[texture(0)]]) { return t.read(uint2(v.at.xy)); }\n"
"kernel void load(texture2d<float> t [[texture(0)]], device uint *out [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
" out[p.y * 256 + p.x] = pack_float_to_unorm4x8(t.read(p)); }\n"
"kernel void fill(texture2d<float, access::write> t [[texture(0)]], constant uint &k [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
" t.write(px(p, k), p); }\n";

static id<MTLDevice> d;
static id<MTLCommandQueue> q;
static id<MTLLibrary> lib;
static id<MTLRenderPipelineState> draw, draw3, same, strip, drawDepth, draw4x;
static id<MTLComputePipelineState> load, fill;
static id<MTLDepthStencilState> writeDepth;

static uint32_t px(uint32_t x, uint32_t y, uint32_t k) {
    return ((x + 3 * y + 7 * k) & 255) | ((x ^ y ^ k) & 255) << 8 | (k & 255) << 16 | 255u << 24;
}
static BOOL is(const uint32_t *p, uint32_t k) {
    for (uint32_t y = 0; y < N; ++y) for (uint32_t x = 0; x < N; ++x) if (p[y * N + x] != px(x, y, k)) return NO;
    return YES;
}
static id<MTLRenderPipelineState> pipeline(NSString *v, NSString *f, int targets, MTLPixelFormat depth, int samples) {
    MTLRenderPipelineDescriptor *r = [MTLRenderPipelineDescriptor new];
    r.vertexFunction = [lib newFunctionWithName:v];
    r.fragmentFunction = [lib newFunctionWithName:f];
    for (int i = 0; i < targets; ++i) r.colorAttachments[i].pixelFormat = MTLPixelFormatRGBA8Unorm;
    r.depthAttachmentPixelFormat = depth;
    r.rasterSampleCount = samples;
    NSError *err = nil;
    id<MTLRenderPipelineState> p = [d newRenderPipelineStateWithDescriptor:r error:&err];
    if (!p) { NSLog(@"%@: %@", f, err); exit(1); }
    return p;
}
static id<MTLTexture> texture(MTLPixelFormat f, MTLStorageMode mode, BOOL mips) {
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:N height:N mipmapped:mips];
    t.storageMode = mode;
    t.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView |
              (f == MTLPixelFormatRGBA8Unorm ? MTLTextureUsageShaderWrite : 0);
    return [d newTextureWithDescriptor:t];
}
static id<MTLRenderCommandEncoder> begin(id<MTLCommandBuffer> cb, id<MTLTexture> t, MTLLoadAction action) {
    MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
    r.colorAttachments[0].texture = t;
    r.colorAttachments[0].loadAction = action;
    r.colorAttachments[0].storeAction = MTLStoreActionStore;
    return [cb renderCommandEncoderWithDescriptor:r];
}
static void paint(id<MTLCommandBuffer> cb, id<MTLTexture> t, uint32_t k) {
    id<MTLRenderCommandEncoder> e = begin(cb, t, MTLLoadActionClear);
    [e setRenderPipelineState:draw];
    [e setFragmentBytes:&k length:4 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
}
static void copyOut(id<MTLCommandBuffer> cb, id<MTLTexture> t, id<MTLBuffer> out) {
    id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(N, N, 1)
              toBuffer:out destinationOffset:0 destinationBytesPerRow:N * 4 destinationBytesPerImage:N * N * 4];
    [b endEncoding];
}
static BOOL done(id<MTLCommandBuffer> cb) {
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.error) NSLog(@"%@", cb.error);
    return cb.status == MTLCommandBufferStatusCompleted;
}
static void get(id<MTLTexture> t, uint32_t *p) {
    [t getBytes:p bytesPerRow:N * 4 fromRegion:MTLRegionMake2D(0, 0, N, N) mipmapLevel:0];
}

typedef BOOL (^Way)(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k);
static int failed;
static void check(const char *name, MTLStorageMode mode, Way way) {
    int wrong = 0;
    id<MTLTexture> t = texture(MTLPixelFormatRGBA8Unorm, mode, NO);
    id<MTLBuffer> out = [d newBufferWithLength:N * N * 4 options:MTLResourceStorageModeShared];
    uint32_t *p = malloc(N * N * 4);
    for (uint32_t k = 1; k <= ROUNDS; ++k) @autoreleasepool { wrong += !way(t, out, p, k * 5); }
    free(p);
    printf("%s %s, %s texture: %d of %d rounds wrong\n", wrong ? "FAIL" : "PASS", name,
           mode == MTLStorageModePrivate ? "private" : mode == MTLStorageModeShared ? "shared" : "managed", wrong, ROUNDS);
    failed |= wrong;
}

int main(void) {
    @autoreleasepool {
        d = MTLCreateSystemDefaultDevice();
        q = [d newCommandQueue];
        NSError *err = nil;
        lib = [d newLibraryWithSource:source options:nil error:&err];
        if (!lib) { NSLog(@"%@", err); return 1; }
        draw = pipeline(@"full", @"draw", 1, 0, 1);
        draw3 = pipeline(@"full", @"draw3", 3, 0, 1);
        same = pipeline(@"full", @"same", 1, 0, 1);
        strip = pipeline(@"strip", @"draw", 1, 0, 1);
        drawDepth = pipeline(@"full", @"draw", 1, MTLPixelFormatDepth32Float, 1);
        draw4x = pipeline(@"full", @"draw", 1, 0, 4);
        load = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"load"] error:&err];
        fill = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"fill"] error:&err];
        if (!load || !fill) { NSLog(@"%@", err); return 1; }
        MTLDepthStencilDescriptor *ds = [MTLDepthStencilDescriptor new];
        ds.depthCompareFunction = MTLCompareFunctionAlways;
        ds.depthWriteEnabled = YES;
        writeDepth = [d newDepthStencilStateWithDescriptor:ds];
        const MTLSize grid = MTLSizeMake(N, N, 1), group = MTLSizeMake(8, 8, 1);

        check("getBytes", MTLStorageModeShared, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
            id<MTLCommandBuffer> cb = [q commandBuffer];
            paint(cb, t, k);
            BOOL ok = done(cb);
            get(t, p);
            return (BOOL)(ok && is(p, k));
        });
        check("synchronize, then getBytes", MTLStorageModeManaged, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
            id<MTLCommandBuffer> cb = [q commandBuffer];
            paint(cb, t, k);
            id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
            [b synchronizeResource:t];
            [b endEncoding];
            BOOL ok = done(cb);
            get(t, p);
            return (BOOL)(ok && is(p, k));
        });
        check("replaceRegion over half, then a pass that keeps the rest", MTLStorageModeShared,
              ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
            id<MTLCommandBuffer> cb = [q commandBuffer];
            paint(cb, t, k);
            BOOL ok = done(cb);
            for (uint32_t y = 0; y < N / 2; ++y) for (uint32_t x = 0; x < N; ++x) p[y * N + x] = px(x, y, k + 1);
            [t replaceRegion:MTLRegionMake2D(0, 0, N, N / 2) mipmapLevel:0 withBytes:p bytesPerRow:N * 4];
            cb = [q commandBuffer];
            [begin(cb, t, MTLLoadActionLoad) endEncoding];
            copyOut(cb, t, out);
            ok &= done(cb);
            const uint32_t *o = out.contents;
            get(t, p);
            for (uint32_t y = 0; y < N; ++y) for (uint32_t x = 0; x < N; ++x)
                ok &= o[y * N + x] == px(x, y, y < N / 2 ? k + 1 : k) && p[y * N + x] == o[y * N + x];
            return ok;
        });
        for (int m = 0; m < 2; ++m) {
            const MTLStorageMode mode = m ? MTLStorageModePrivate : MTLStorageModeShared;
            check("copy to a buffer", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k);
                copyOut(cb, t, out);
                return (BOOL)(done(cb) && is(out.contents, k));
            });
            check("copy to a texture, drawn over before", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLTexture> to = texture(MTLPixelFormatRGBA8Unorm, mode, NO);
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, to, k + 1);
                paint(cb, t, k);
                id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
                [b copyFromTexture:t toTexture:to];
                [b endEncoding];
                paint(cb, t, k + 2);
                copyOut(cb, to, out);
                BOOL ok = done(cb) && is(out.contents, k);
                cb = [q commandBuffer];
                copyOut(cb, t, out);
                return (BOOL)(ok && done(cb) && is(out.contents, k + 2));
            });
            check("read by the next pass, then drawn over", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLTexture> to = texture(MTLPixelFormatRGBA8Unorm, mode, NO);
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k);
                id<MTLRenderCommandEncoder> e = begin(cb, to, MTLLoadActionDontCare);
                [e setRenderPipelineState:same];
                [e setFragmentTexture:t atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
                paint(cb, t, k + 1);
                copyOut(cb, to, out);
                return (BOOL)(done(cb) && is(out.contents, k));
            });
            check("read by a compute function", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k);
                id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
                [e setComputePipelineState:load];
                [e setTexture:t atIndex:0];
                [e setBuffer:out offset:0 atIndex:0];
                [e dispatchThreads:grid threadsPerThreadgroup:group];
                [e endEncoding];
                return (BOOL)(done(cb) && is(out.contents, k));
            });
            check("written by a compute function after a pass, then kept", mode,
                  ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k);
                id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
                const uint32_t next = k + 1;
                [e setComputePipelineState:fill];
                [e setTexture:t atIndex:0];
                [e setBytes:&next length:4 atIndex:0];
                [e dispatchThreads:grid threadsPerThreadgroup:group];
                [e endEncoding];
                [begin(cb, t, MTLLoadActionLoad) endEncoding];
                copyOut(cb, t, out);
                return (BOOL)(done(cb) && is(out.contents, next));
            });
            check("a view of it", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLTexture> view = [t newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Uint];
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k);
                copyOut(cb, view, out);
                BOOL ok = done(cb) && is(out.contents, k);
                if (mode == MTLStorageModeShared) { get(view, p); ok &= is(p, k); }
                return ok;
            });
            check("smaller levels", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLTexture> mips = texture(MTLPixelFormatRGBA8Unorm, mode, YES);
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, mips, k);
                id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
                [b generateMipmapsForTexture:mips];
                [b copyFromTexture:mips sourceSlice:0 sourceLevel:3 sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake(N / 8, N / 8, 1) toBuffer:out destinationOffset:0
                    destinationBytesPerRow:N * 4 destinationBytesPerImage:N * N * 4];
                [b endEncoding];
                BOOL ok = done(cb);
                const uint32_t *o = out.contents;
                for (int y = 0; y < N / 8; ++y) for (int x = 0; x < N / 8; ++x) ok &= (o[y * N + x] >> 16 & 255) == k;
                return ok;
            });
            check("a target of three", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLTexture> all[3] = { t, texture(MTLPixelFormatRGBA8Unorm, mode, NO), texture(MTLPixelFormatRGBA8Unorm, mode, NO) };
                MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
                for (int i = 0; i < 3; ++i) {
                    r.colorAttachments[i].texture = all[i];
                    r.colorAttachments[i].loadAction = MTLLoadActionClear;
                    r.colorAttachments[i].storeAction = MTLStoreActionStore;
                }
                BOOL ok = YES;
                for (uint32_t i = 0; i < 3; ++i) {
                    id<MTLCommandBuffer> cb = [q commandBuffer];
                    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
                    const uint32_t base = k + i;
                    [e setRenderPipelineState:draw3];
                    [e setFragmentBytes:&base length:4 atIndex:0];
                    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                    [e endEncoding];
                    copyOut(cb, all[i], out);
                    ok &= done(cb) && is(out.contents, base + i);
                }
                return ok;
            });
            check("drawn with 4 samples", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                               width:N height:N mipmapped:NO];
                td.textureType = MTLTextureType2DMultisample;
                td.sampleCount = 4;
                td.storageMode = MTLStorageModePrivate;
                td.usage = MTLTextureUsageRenderTarget;
                MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
                r.colorAttachments[0].texture = [d newTextureWithDescriptor:td];
                r.colorAttachments[0].resolveTexture = t;
                r.colorAttachments[0].loadAction = MTLLoadActionClear;
                r.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
                id<MTLCommandBuffer> cb = [q commandBuffer];
                paint(cb, t, k + 1);
                id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
                [e setRenderPipelineState:draw4x];
                [e setFragmentBytes:&k length:4 atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
                copyOut(cb, t, out);
                return (BOOL)(done(cb) && is(out.contents, k));
            });
            check("depth of a pass", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
                id<MTLTexture> z = texture(MTLPixelFormatDepth32Float, MTLStorageModePrivate, NO);
                r.colorAttachments[0].texture = t;
                r.colorAttachments[0].loadAction = MTLLoadActionClear;
                r.colorAttachments[0].storeAction = MTLStoreActionStore;
                r.depthAttachment.texture = z;
                r.depthAttachment.loadAction = MTLLoadActionClear;
                r.depthAttachment.storeAction = MTLStoreActionStore;
                id<MTLCommandBuffer> cb = [q commandBuffer];
                id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
                [e setRenderPipelineState:drawDepth];
                [e setDepthStencilState:writeDepth];
                [e setViewport:(MTLViewport){ 0, 0, N, N, k / 256.0, k / 256.0 }];
                [e setFragmentBytes:&k length:4 atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
                copyOut(cb, z, out);
                BOOL ok = done(cb);
                const float *f = out.contents;
                for (int i = 0; i < N * N; ++i) ok &= f[i] == k / 256.0f;
                cb = [q commandBuffer];
                copyOut(cb, t, out);
                return (BOOL)(ok && done(cb) && is(out.contents, k));
            });
            check("more buffers than one job holds, changed after each command buffer", mode,
                  ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                static id<MTLBuffer> strips[MANY];
                static float *memory[MANY];
                BOOL ok = YES;
                for (int turn = 0; turn < 2; ++turn) {
                    id<MTLCommandBuffer> cb = [q commandBuffer];
                    paint(cb, t, k + 9);
                    id<MTLRenderCommandEncoder> e = begin(cb, t, MTLLoadActionLoad);
                    [e setRenderPipelineState:strip];
                    [e setFragmentBytes:&k length:4 atIndex:0];
                    for (int i = 0; i < MANY; ++i) {
                        if (!strips[i]) {
                            memory[i] = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
                            strips[i] = [d newBufferWithBytesNoCopy:memory[i] length:16384 options:MTLResourceStorageModeShared
                                                        deallocator:nil];
                        }
                        /* the second time the strips cover the picture from the other end */
                        const int s = turn ? MANY - 1 - i : i;
                        const float a = 1 - 2.0f * s / MANY, b = s == MANY - 1 ? -1 : 1 - 2.0f * (s + 1) / MANY;
                        const float v[16] = { -1, a, 0, 1, 1, a, 0, 1, -1, b, 0, 1, 1, b, 0, 1 };
                        memcpy(memory[i], v, sizeof(v));
                        [e setVertexBuffer:strips[i] offset:0 atIndex:0];
                        [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                    }
                    [e endEncoding];
                    copyOut(cb, t, out);
                    ok &= done(cb) && is(out.contents, k);
                }
                return ok;
            });
            check("a pass that counts pixels", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLBuffer> counts = [d newBufferWithLength:16 options:MTLResourceStorageModeShared];
                id<MTLCommandBuffer> cb = [q commandBuffer];
                for (int counting = 0; counting < 2; ++counting) {
                    MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
                    r.colorAttachments[0].texture = t;
                    r.colorAttachments[0].loadAction = MTLLoadActionClear;
                    r.colorAttachments[0].storeAction = MTLStoreActionStore;
                    r.visibilityResultBuffer = counts;
                    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
                    const uint32_t v = k + !counting;
                    [e setRenderPipelineState:draw];
                    [e setFragmentBytes:&v length:4 atIndex:0];
                    if (counting) [e setVisibilityResultMode:MTLVisibilityResultModeCounting offset:8];
                    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                    [e endEncoding];
                }
                copyOut(cb, t, out);
                return (BOOL)(done(cb) && is(out.contents, k) && ((uint64_t *)counts.contents)[1] == N * N);
            });
            check("two command buffers in a row", mode, ^(id<MTLTexture> t, id<MTLBuffer> out, uint32_t *p, uint32_t k) {
                id<MTLCommandBuffer> first = [q commandBuffer], second = [q commandBuffer];
                paint(first, t, k);
                [first commit];
                copyOut(second, t, out);
                paint(second, t, k + 1);
                BOOL ok = done(second) && is(out.contents, k);
                second = [q commandBuffer];
                copyOut(second, t, out);
                return (BOOL)(ok && done(second) && is(out.contents, k + 1));
            });
        }
        printf("%s\n", failed ? "FAILED" : "all right");
        return failed != 0;
    }
}
