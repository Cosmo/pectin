// Fragment functions that write to buffers and textures: which pixels write, and who sees it afterwards.
// Runs on any Mac. No screen required. Build with -fobjc-arc -framework Metal -framework Foundation.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

enum { N = 64 };

static NSString *source = @"#include <metal_stdlib>\nusing namespace metal;\n"
"struct V { float4 at [[position]]; float2 uv; };\n"
// The vertex buffer has the slot that the fragment functions write to.
"vertex V corner(uint i [[vertex_id]], device const float4 *v [[buffer(0)]]) { return { v[i], v[i].xy }; }\n"
"static uint at(V v) { return uint(v.at.y) * 64 + uint(v.at.x); }\n"
"fragment float4 plain(V v [[stage_in]]) { return 1; }\n"
"fragment float4 store(V v [[stage_in]], device uint *out [[buffer(0)]]) { out[at(v)] = at(v) + 1; return 1; }\n"
"fragment float4 bytes(V v [[stage_in]], device uchar *out [[buffer(0)]]) { out[at(v)] = uchar(at(v) * 7); return 1; }\n"
"fragment float4 sum(V v [[stage_in]], device uint *out [[buffer(0)]], constant uint &k [[buffer(1)]]) {\n"
" out[at(v)] = out[at(v)] + k; return 1; }\n"
"fragment float4 count(V v [[stage_in]], device atomic_uint *n [[buffer(0)]]) {\n"
" atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return float4(fwidth(v.uv), 0, 1) + 1; }\n"
"[[early_fragment_tests]] fragment float4 countEarly(V v [[stage_in]], device atomic_uint *n [[buffer(0)]]) {\n"
" atomic_fetch_add_explicit(n, 1, memory_order_relaxed); return 1; }\n"
"fragment float4 cut(V v [[stage_in]], device uint *a [[buffer(0)]], device uint *b [[buffer(1)]]) {\n"
" a[at(v)] = 1; if ((uint(v.at.x) + uint(v.at.y)) & 1) discard_fragment(); b[at(v)] = 1; return 1; }\n"
"fragment void nothing(V v [[stage_in]], device uint *out [[buffer(0)]]) { out[at(v)] = at(v) + 1; }\n"
"struct Args { device uint *out; };\n"
"fragment float4 indirect(V v [[stage_in]], device Args &a [[buffer(0)]]) { a.out[at(v)] = at(v) + 1; return 1; }\n"
"static float4 px(uint2 p) { return float4(p.x * 4, p.y * 4, (p.x ^ p.y) * 4, 255) / 255; }\n"
"fragment float4 image(V v [[stage_in]], texture2d<float, access::write> t [[texture(0)]]) {\n"
" t.write(px(uint2(v.at.xy)), uint2(v.at.xy)); return 1; }\n"
"fragment float4 layer(V v [[stage_in]], texture2d_array<float, access::write> t [[texture(0)]]) {\n"
" t.write(px(uint2(v.at.xy)), uint2(v.at.xy), 2); return 1; }\n"
"fragment float4 level(V v [[stage_in]], texture2d<float, access::write> t [[texture(0)]]) {\n"
" t.write(px(uint2(v.at.xy)), uint2(v.at.xy), 1); return 1; }\n"
"fragment float4 volume(V v [[stage_in]], texture3d<float, access::write> t [[texture(0)]]) {\n"
" t.write(px(uint2(v.at.xy)), uint3(uint2(v.at.xy), 3)); return 1; }\n"
"fragment float4 again(V v [[stage_in]], texture2d<uint, access::read_write> t [[texture(0)]]) {\n"
" uint2 p = uint2(v.at.xy); t.write(t.read(p).x * 2 + 1, p); return 1; }\n"
"fragment float4 outside(V v [[stage_in]], texture2d<float, access::write> t [[texture(0)]]) {\n"
" t.write(px(uint2(v.at.xy)), uint2(v.at.xy) + 32); return 1; }\n"
"fragment float4 sampled(V v [[stage_in]], texture2d<float> t [[texture(0)]]) {\n"
" return t.sample(sampler(coord::pixel), v.at.xy); }\n"
"kernel void twice(device uint *a [[buffer(0)]], uint i [[thread_position_in_grid]]) { a[i] *= 2; }\n";

static id<MTLDevice> d;
static id<MTLCommandQueue> q;
static id<MTLLibrary> lib;
static id<MTLBuffer> quad, corner;
static int failed;

static uint32_t px(uint32_t i) {
    const uint32_t x = i % N, y = i / N;
    return x * 4 | y * 4 << 8 | (x ^ y) * 4 << 16 | 255u << 24;
}

typedef struct { MTLPixelFormat color, depth; int samples; } Kind;
static const Kind simple = { MTLPixelFormatRGBA8Unorm, 0, 1 };

static id<MTLRenderPipelineState> pipeline(NSString *f, Kind k) {
    static NSMutableDictionary *kept;
    if (!kept) kept = [NSMutableDictionary new];
    NSString *key = [NSString stringWithFormat:@"%@ %d %d %d", f, (int)k.color, (int)k.depth, k.samples];
    if (kept[key]) return kept[key];
    MTLRenderPipelineDescriptor *r = [MTLRenderPipelineDescriptor new];
    r.vertexFunction = [lib newFunctionWithName:@"corner"];
    r.fragmentFunction = [lib newFunctionWithName:f];
    r.colorAttachments[0].pixelFormat = k.color;
    r.depthAttachmentPixelFormat = k.depth;
    r.rasterSampleCount = k.samples;
    NSError *err = nil;
    id<MTLRenderPipelineState> p = [d newRenderPipelineStateWithDescriptor:r error:&err];
    if (!p) printf("     %s: %s\n", f.UTF8String, err.localizedDescription.UTF8String);
    kept[key] = p;
    return p;
}
static id<MTLTexture> texture(MTLTextureType type, MTLPixelFormat f, int samples, MTLTextureUsage usage, MTLStorageMode mode) {
    MTLTextureDescriptor *t = [MTLTextureDescriptor new];
    t.textureType = type;
    t.pixelFormat = f;
    t.width = t.height = N;
    t.sampleCount = samples;
    if (type == MTLTextureType2DArray) t.arrayLength = 4;
    if (type == MTLTextureType3D) t.depth = 4;
    if (type == MTLTextureType2D && (usage & MTLTextureUsageShaderWrite)) t.mipmapLevelCount = 2;
    t.usage = usage;
    t.storageMode = mode;
    return [d newTextureWithDescriptor:t];
}
static id<MTLTexture> target(void) {
    return texture(MTLTextureType2D, MTLPixelFormatRGBA8Unorm, 1, MTLTextureUsageRenderTarget, MTLStorageModeShared);
}
static id<MTLBuffer> words(uint32_t fill) {
    id<MTLBuffer> b = [d newBufferWithLength:N * N * 4 options:MTLResourceStorageModeShared];
    for (int i = 0; i < N * N; i++) ((uint32_t *)b.contents)[i] = fill;
    return b;
}
static id<MTLRenderCommandEncoder> begin(id<MTLCommandBuffer> cb, id<MTLTexture> t, id<MTLTexture> depth) {
    MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
    if (t) {
        r.colorAttachments[0].texture = t;
        r.colorAttachments[0].loadAction = MTLLoadActionClear;
        r.colorAttachments[0].storeAction = MTLStoreActionStore;
    } else {
        r.renderTargetWidth = r.renderTargetHeight = N;
        r.defaultRasterSampleCount = 1;
    }
    if (depth) {
        r.depthAttachment.texture = depth;
        r.depthAttachment.loadAction = MTLLoadActionClear;
        r.depthAttachment.clearDepth = 1;
        r.depthAttachment.storeAction = MTLStoreActionDontCare;
    }
    return [cb renderCommandEncoderWithDescriptor:r];
}
static BOOL done(id<MTLCommandBuffer> cb) {
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.error) printf("     %s\n", cb.error.localizedDescription.UTF8String);
    return cb.status == MTLCommandBufferStatusCompleted;
}
static void draw(id<MTLRenderCommandEncoder> e, NSString *f, Kind k, id<MTLBuffer> shape, int vertices) {
    id<MTLRenderPipelineState> p = pipeline(f, k);
    if (!p) return;
    [e setRenderPipelineState:p];
    [e setVertexBuffer:shape offset:0 atIndex:0];
    [e drawPrimitives:vertices == 3 ? MTLPrimitiveTypeTriangle : MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:vertices];
}
static int covered(id<MTLTexture> t) {
    uint32_t p[N * N];
    [t getBytes:p bytesPerRow:N * 4 fromRegion:MTLRegionMake2D(0, 0, N, N) mipmapLevel:0];
    int n = 0;
    for (int i = 0; i < N * N; i++) n += (p[i] & 0xffffff) != 0;   // cleared to opaque black
    return n;
}
static void check(const char *name, BOOL ok, int wrong, const char *what) {
    printf("%s %s: %d %s%s\n", ok && !wrong ? "PASS" : "FAIL", name, wrong, what, ok ? "" : ", the GPU work failed");
    failed |= !ok || wrong;
}
static int differ(id<MTLBuffer> b, uint32_t (^want)(uint32_t i)) {
    int n = 0;
    for (uint32_t i = 0; i < N * N; i++) n += ((uint32_t *)b.contents)[i] != want(i);
    return n;
}
static int texels(id<MTLTexture> t, int level, int slice, int z, uint32_t (^want)(uint32_t x, uint32_t y)) {
    uint32_t p[N * N];
    const int w = N >> level;
    [t getBytes:p bytesPerRow:w * 4 bytesPerImage:w * w * 4 fromRegion:MTLRegionMake3D(0, 0, z, w, w, 1) mipmapLevel:level slice:slice];
    int n = 0;
    for (int i = 0; i < w * w; i++) n += p[i] != want(i % w, i / w);
    return n;
}

static void buffers(void) {
    uint32_t (^index)(uint32_t) = ^(uint32_t i) { return i + 1; };
    id<MTLBuffer> out = words(0);
    float before[16];
    memcpy(before, quad.contents, sizeof(before));
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLRenderCommandEncoder> e = begin(cb, target(), nil);
    [e setFragmentBuffer:out offset:0 atIndex:0];
    draw(e, @"store", simple, quad, 4);
    [e endEncoding];
    BOOL ok = done(cb);
    check("store to a buffer", ok, differ(out, index), "of 4096 values wrong");
    check("the vertex buffer in the same slot", ok, memcmp(before, quad.contents, sizeof(before)) != 0, "changes");
    memcpy(quad.contents, before, sizeof(before));

    out = words(0);
    cb = [q commandBuffer];
    e = begin(cb, target(), nil);
    [e setFragmentBuffer:out offset:0 atIndex:0];
    draw(e, @"bytes", simple, quad, 4);
    [e endEncoding];
    ok = done(cb);
    int wrong = 0;
    for (int i = 0; i < N * N; i++) wrong += ((uint8_t *)out.contents)[i] != (uint8_t)(i * 7);
    check("store bytes", ok, wrong, "of 4096 values wrong");

    out = words(0);
    cb = [q commandBuffer];
    e = begin(cb, nil, nil);
    [e setFragmentBuffer:out offset:0 atIndex:0];
    draw(e, @"nothing", (Kind){ 0, 0, 1 }, quad, 4);
    [e endEncoding];
    ok = done(cb);
    check("a pass without attachments", ok, differ(out, index), "of 4096 values wrong");

    out = words(0);
    id<MTLBuffer> args = [d newBufferWithLength:8 options:MTLResourceStorageModeShared];
    *(uint64_t *)args.contents = out.gpuAddress;
    cb = [q commandBuffer];
    e = begin(cb, target(), nil);
    [e setFragmentBuffer:args offset:0 atIndex:0];
    [e useResource:out usage:MTLResourceUsageWrite stages:MTLRenderStageFragment];
    draw(e, @"indirect", simple, quad, 4);
    [e endEncoding];
    ok = done(cb);
    check("store through an argument buffer", ok, differ(out, index), "of 4096 values wrong");

    // later work in the same command buffer: a kernel, then another pass
    out = words(3);
    cb = [q commandBuffer];
    for (uint32_t k = 1; k <= 2; k++) {
        e = begin(cb, target(), nil);
        [e setFragmentBuffer:out offset:0 atIndex:0];
        [e setFragmentBytes:&k length:4 atIndex:1];
        draw(e, @"sum", simple, quad, 4);
        [e endEncoding];
        id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder];
        NSError *err = nil;
        [c setComputePipelineState:[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"twice"] error:&err]];
        [c setBuffer:out offset:0 atIndex:0];
        [c dispatchThreads:MTLSizeMake(N * N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [c endEncoding];
    }
    ok = done(cb);
    check("passes and kernels in turn", ok, differ(out, ^(uint32_t i) { return 20u; }), "of 4096 values wrong");
}

static void pixels(void) {
    // only the pixels a triangle covers write, not the ones next to it that help with derivatives
    for (int samples = 1; samples <= 4; samples += 3) {
        const Kind k = { MTLPixelFormatRGBA8Unorm, 0, samples };
        id<MTLBuffer> n = words(0);
        id<MTLTexture> t = target();
        id<MTLTexture> many = samples == 1 ? t : texture(MTLTextureType2DMultisample, MTLPixelFormatRGBA8Unorm, samples,
                                                         MTLTextureUsageRenderTarget, MTLStorageModePrivate);
        id<MTLCommandBuffer> cb = [q commandBuffer];
        MTLRenderPassDescriptor *r = [MTLRenderPassDescriptor new];
        r.colorAttachments[0].texture = many;
        r.colorAttachments[0].loadAction = MTLLoadActionClear;
        r.colorAttachments[0].storeAction = samples == 1 ? MTLStoreActionStore : MTLStoreActionMultisampleResolve;
        if (samples > 1) r.colorAttachments[0].resolveTexture = t;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:r];
        [e setFragmentBuffer:n offset:0 atIndex:0];
        draw(e, @"count", k, corner, 3);
        [e endEncoding];
        BOOL ok = done(cb);
        const int got = *(int *)n.contents, want = covered(t);
        printf("     %d samples: %d writes, %d pixels are covered\n", samples, got, want);
        // Apple's GPUs may run a function that writes once per sample
        const int wrong = got < want ? want - got : got > want * samples ? got - want * samples : 0;
        check(samples == 1 ? "pixels that write" : "pixels that write, 4 samples", ok && want > 100, wrong, "too many or too few");
    }

    // a hidden pixel writes, unless the function asks for early tests
    for (int early = 0; early < 2; early++) {
        const Kind k = { MTLPixelFormatRGBA8Unorm, MTLPixelFormatDepth32Float, 1 };
        MTLDepthStencilDescriptor *ds = [MTLDepthStencilDescriptor new];
        ds.depthCompareFunction = MTLCompareFunctionLess;
        ds.depthWriteEnabled = YES;
        id<MTLBuffer> n = words(0), near = [d newBufferWithBytes:quad.contents length:64 options:0];
        for (int i = 0; i < 4; i++) {
            float *v = (float *)near.contents + 4 * i;
            v[0] = v[0] > 0 ? 0 : -1;   // the left half
            v[2] = 0.1f;
        }
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLRenderCommandEncoder> e = begin(cb, target(), texture(MTLTextureType2D, k.depth, 1, MTLTextureUsageRenderTarget, MTLStorageModePrivate));
        [e setDepthStencilState:[d newDepthStencilStateWithDescriptor:ds]];
        [e setFragmentBuffer:n offset:0 atIndex:0];
        draw(e, @"plain", k, near, 4);
        draw(e, early ? @"countEarly" : @"count", k, quad, 4);
        [e endEncoding];
        BOOL ok = done(cb);
        const int got = *(int *)n.contents, want = early ? N * N / 2 : N * N;
        printf("     %d of 4096 pixels wrote, half of them hidden\n", got);
        check(early ? "hidden pixels with early tests" : "hidden pixels", ok, abs(got - want), "too many or too few");
    }

    id<MTLBuffer> a = words(0), b = words(0);
    id<MTLTexture> t = target();
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLRenderCommandEncoder> e = begin(cb, t, nil);
    [e setFragmentBuffer:a offset:0 atIndex:0];
    [e setFragmentBuffer:b offset:0 atIndex:1];
    draw(e, @"cut", simple, quad, 4);
    [e endEncoding];
    BOOL ok = done(cb);
    check("before discard_fragment()", ok, differ(a, ^(uint32_t i) { return 1u; }), "of 4096 values wrong");
    check("after discard_fragment()", ok, differ(b, ^(uint32_t i) { return (i % N + i / N) & 1 ? 0u : 1u; }), "of 4096 values wrong");
    check("the picture with discarded pixels", ok, abs(covered(t) - N * N / 2), "pixels too many or too few");
}

static void textures(void) {
    const MTLTextureUsage usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
    uint32_t (^full)(uint32_t, uint32_t) = ^(uint32_t x, uint32_t y) { return px(y * N + x); };
    struct { NSString *f; MTLTextureType type; int level, slice, z; } ways[] = {
        { @"image", MTLTextureType2D, 0, 0, 0 }, { @"layer", MTLTextureType2DArray, 0, 2, 0 },
        { @"level", MTLTextureType2D, 1, 0, 0 }, { @"volume", MTLTextureType3D, 0, 0, 3 },
    };
    for (int i = 0; i < 4; i++) {
        id<MTLTexture> t = texture(ways[i].type, MTLPixelFormatRGBA8Unorm, 1, usage, MTLStorageModeShared);
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLRenderCommandEncoder> e = begin(cb, target(), nil);
        [e setFragmentTexture:t atIndex:0];
        draw(e, ways[i].f, simple, quad, 4);
        [e endEncoding];
        BOOL ok = done(cb);
        check([NSString stringWithFormat:@"write to a texture (%@)", ways[i].f].UTF8String, ok,
              texels(t, ways[i].level, ways[i].slice, ways[i].z, full), "texels wrong");
    }

    // writes outside the texture are dropped
    id<MTLTexture> t = texture(MTLTextureType2D, MTLPixelFormatRGBA8Unorm, 1, usage, MTLStorageModeShared);
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLRenderCommandEncoder> e = begin(cb, target(), nil);
    [e setFragmentTexture:t atIndex:0];
    draw(e, @"outside", simple, quad, 4);
    [e endEncoding];
    BOOL ok = done(cb);
    check("write outside a texture", ok, texels(t, 0, 0, 0, ^(uint32_t x, uint32_t y) {
        return x < 32 || y < 32 ? 0 : px((y - 32) * N + x - 32); }), "texels wrong");

    t = texture(MTLTextureType2D, MTLPixelFormatR32Uint, 1, usage, MTLStorageModeShared);
    for (int round = 0; round < 3; round++) {
        cb = [q commandBuffer];
        e = begin(cb, target(), nil);
        [e setFragmentTexture:t atIndex:0];
        draw(e, @"again", simple, quad, 4);
        [e endEncoding];
        ok = done(cb);
    }
    check("read and write a texture", ok, texels(t, 0, 0, 0, ^(uint32_t x, uint32_t y) { return 7u; }), "texels wrong");

    // a texture that was sampled before shows what a fragment function wrote since
    t = texture(MTLTextureType2D, MTLPixelFormatRGBA8Unorm, 1, usage, MTLStorageModePrivate);
    int wrong = 0;
    for (int round = 0; round < 2; round++) {
        id<MTLTexture> seen = target();
        cb = [q commandBuffer];
        if (round) {
            e = begin(cb, target(), nil);
            [e setFragmentTexture:t atIndex:0];
            draw(e, @"image", simple, quad, 4);
            [e endEncoding];
        }
        e = begin(cb, seen, nil);
        [e setFragmentTexture:t atIndex:0];
        draw(e, @"sampled", simple, quad, 4);
        [e endEncoding];
        ok = done(cb);
        if (round) wrong = texels(seen, 0, 0, 0, full);
    }
    check("sample a texture after writing to it", ok, wrong, "pixels wrong");
}

int main(void) {
    @autoreleasepool {
        d = MTLCreateSystemDefaultDevice();
        q = [d newCommandQueue];
        NSError *err = nil;
        lib = [d newLibraryWithSource:source options:nil error:&err];
        if (!lib) { NSLog(@"%@", err); return 1; }
        printf("%s\n", d.name.UTF8String);
        const float q4[16] = { -1, 1, .5, 1, 1, 1, .5, 1, -1, -1, .5, 1, 1, -1, .5, 1 };
        const float t3[12] = { -.93, .97, .5, 1, .91, .13, .5, 1, -.37, -.89, .5, 1 };
        quad = [d newBufferWithBytes:q4 length:sizeof(q4) options:MTLResourceStorageModeShared];
        corner = [d newBufferWithBytes:t3 length:sizeof(t3) options:MTLResourceStorageModeShared];
        buffers();
        pixels();
        textures();
        puts(failed ? "FAILED" : "PASSED");
        return failed;
    }
}
