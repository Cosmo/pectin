// Dispatches wait in their command buffer and run together. Copies, passes and the CPU have to see what Metal promises:
// command buffers run in the order of their commits, a dispatch sees what the CPU wrote before the commit, and resources
// stay until the work is done. Then measures many small dispatches on a buffer that the CPU uses. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation waiting_dispatches.m -o waiting_dispatches
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach_time.h>
#include <stdio.h>

enum { N = 4096, SIDE = 64, ROUNDS = 100 };   // a buffer holds a texture of SIDE x SIDE

static id<MTLDevice> gDevice;
static id<MTLCommandQueue> gQueue;
static id<MTLComputePipelineState> gAdd, gCopy, gLoad, gLoadArgument;
static id<MTLRenderPipelineState> gGray, gStore;
static id<MTLArgumentEncoder> gArgument;
static MTLTextureDescriptor *gTarget;
static int gChecks, gFailed;

static void check(bool right, NSString *what) {
    @synchronized(gDevice) {
        gChecks++;
        if (!right && ++gFailed <= 20) printf("FAIL %s\n", what.UTF8String);
    }
}

// value, value + 1, ...
static id<MTLBuffer> buffer(uint32_t value) {
    id<MTLBuffer> b = [gDevice newBufferWithLength:N * 4 options:0];
    for (uint32_t i = 0; i < N; i++) ((uint32_t *)b.contents)[i] = value + i;
    return b;
}

static bool holds(id<MTLBuffer> b, uint32_t value) {
    for (uint32_t i = 0; i < N; i++)
        if (((const uint32_t *)b.contents)[i] != value + i) return false;
    return true;
}

static void dispatch(id<MTLComputeCommandEncoder> e, id<MTLComputePipelineState> p, NSUInteger threads) {
    [e setComputePipelineState:p];
    [e dispatchThreads:MTLSizeMake(threads, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
}

static void add(id<MTLComputeCommandEncoder> e, id<MTLBuffer> b, uint32_t more) {
    [e setBuffer:b offset:0 atIndex:0];
    [e setBytes:&more length:4 atIndex:1];
    dispatch(e, gAdd, N);
}

static void copy(id<MTLComputeCommandEncoder> e, id<MTLBuffer> to, id<MTLBuffer> from) {
    [e setBuffer:to offset:0 atIndex:0];
    [e setBuffer:from offset:0 atIndex:1];
    dispatch(e, gCopy, N);
}

static void load(id<MTLComputeCommandEncoder> e, id<MTLBuffer> to, id<MTLTexture> from) {
    [e setComputePipelineState:gLoad];
    [e setTexture:from atIndex:0];
    [e setBuffer:to offset:0 atIndex:0];
    [e dispatchThreads:MTLSizeMake(SIDE, SIDE, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
}

static void compute(id<MTLCommandBuffer> c, void (^work)(id<MTLComputeCommandEncoder>)) {
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    work(e);
    [e endEncoding];
}

static void blit(id<MTLCommandBuffer> c, id<MTLBuffer> to, id<MTLBuffer> from) {
    id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e copyFromBuffer:from sourceOffset:0 toBuffer:to destinationOffset:0 size:N * 4];
    [e endEncoding];
}

// fills a texture with the words of a buffer, or with a gray
static void pass(id<MTLCommandBuffer> c, id<MTLTexture> t, id<MTLBuffer> from, float gray) {
    MTLRenderPassDescriptor *d = [MTLRenderPassDescriptor renderPassDescriptor];
    d.colorAttachments[0].texture = t;
    d.colorAttachments[0].loadAction = MTLLoadActionClear;
    d.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:d];
    [e setRenderPipelineState:from ? gStore : gGray];
    if (from) [e setFragmentBuffer:from offset:0 atIndex:0];
    else [e setFragmentBytes:&gray length:4 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
}

static void commit(id<MTLCommandBuffer> c) {
    [c commit];
    [c waitUntilCompleted];
    if (c.error) check(false, c.error.description);
}

static void orders(id<MTLCommandQueue> queue, uint32_t k, bool alone) {
    id<MTLBuffer> x = buffer(1), y = buffer(7), z = buffer(0);
    id<MTLCommandBuffer> a = [queue commandBuffer], b = [queue commandBuffer], c = [queue commandBuffer];
    compute(a, ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); });
    blit(b, y, x);
    [a commit];
    commit(b);
    check(holds(x, 1 + k) && holds(y, 1 + k), @"a copy in the next command buffer");

    a = [queue commandBuffer], b = [queue commandBuffer];
    compute(a, ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); });
    compute(b, ^(id<MTLComputeCommandEncoder> e) { copy(e, y, x); add(e, y, 5); });
    [a commit];
    commit(b);
    check(holds(y, 1 + 2 * k + 5), @"dispatches in the next command buffer");

    // Pectin runs copies and passes while they are encoded, and what waits before them. Those of other threads do it too.
    if (alone) {
        x = buffer(1), a = [queue commandBuffer], b = [queue commandBuffer];
        compute(a, ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); });
        compute(b, ^(id<MTLComputeCommandEncoder> e) { copy(e, y, x); });
        commit(b);
        commit(a);
        check(holds(y, 1) && holds(x, 1 + k), @"the second one is committed first");
    }

    x = buffer(1), a = [queue commandBuffer], b = [queue commandBuffer];
    id<MTLTexture> t = [gDevice newTextureWithDescriptor:gTarget];
    compute(a, ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); });
    pass(b, t, x, 0);
    compute(c, ^(id<MTLComputeCommandEncoder> e) { load(e, z, t); });
    [a commit];
    [b commit];
    commit(c);
    check(holds(z, 1 + k), @"a pass between dispatches, each in a command buffer of its own");
}

static void promises(uint32_t k) {
    id<MTLBuffer> x = buffer(1);
    @autoreleasepool { compute([gQueue commandBuffer], ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); }); }
    commit([gQueue commandBuffer]);
    check(holds(x, 1), @"a command buffer that is never committed");

    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    compute(c, ^(id<MTLComputeCommandEncoder> e) { add(e, x, k); });
    for (uint32_t i = 0; i < N; i++) ((uint32_t *)x.contents)[i] = 900 + i;
    commit(c);
    check(holds(x, 900 + k), @"the CPU writes after the encoding and before the commit");
}

// a texture that only an argument buffer names, released after the encoding, while another one takes its memory
static void lifetime(int round) {
    id<MTLBuffer> arguments = [gDevice newBufferWithLength:gArgument.encodedLength options:0], out = buffer(0);
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    id<MTLHeap> heap = nil;
    if (round & 1) {
        MTLHeapDescriptor *d = [MTLHeapDescriptor new];
        d.size = 1 << 20;
        d.storageMode = MTLStorageModePrivate;
        heap = [gDevice newHeapWithDescriptor:d];
    }
    id<MTLTexture> (^texture)(float) = ^(float gray) {
        id<MTLTexture> t = heap ? [heap newTextureWithDescriptor:gTarget] : [gDevice newTextureWithDescriptor:gTarget];
        id<MTLCommandBuffer> first = [gQueue commandBuffer];
        pass(first, t, nil, gray);
        commit(first);
        return t;
    };
    const int gray = round * 53 % 200 + 20;
    @autoreleasepool {
        id<MTLTexture> t = texture(gray / 255.0f);
        [gArgument setArgumentBuffer:arguments offset:0];
        [gArgument setTexture:t atIndex:0];
        compute(c, ^(id<MTLComputeCommandEncoder> e) {
            [e setComputePipelineState:gLoadArgument];
            [e setBuffer:arguments offset:0 atIndex:0];
            [e setBuffer:out offset:0 atIndex:1];
            if (heap && round & 2) [e useHeap:heap];
            [e useResource:t usage:MTLResourceUsageRead];
            [e dispatchThreads:MTLSizeMake(SIDE, SIDE, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        });
    }
    id<MTLTexture> other = texture(1);
    commit(c);
    bool right = other != nil;
    for (int i = 0; i < N && right; i++) right = ((const uint32_t *)out.contents)[i] == (0xff000000u | gray * 0x010101u);
    check(right, heap ? @"a released texture of a heap" : @"a released texture");
}

// more buffers than the driver keeps track of for one command buffer
static void many(void) {
    enum { MANY = 400 };
    NSMutableArray<id<MTLBuffer>> *all = [NSMutableArray array];
    for (uint32_t i = 0; i < MANY; i++) [all addObject:buffer(i)];
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    compute(c, ^(id<MTLComputeCommandEncoder> e) {
        for (int again = 0; again < 2; again++)
            for (uint32_t i = 0; i < MANY; i++) add(e, all[i], 1000 + i);
        for (int i = 1; i < MANY; i += 2) copy(e, all[i], all[i - 1]);
    });
    commit(c);
    for (uint32_t i = 0; i < MANY; i++) check(holds(all[i], (i & ~1u) + 2 * (1000 + (i & ~1u))), @"one of 400 buffers");
}

static void measure(size_t bytes, int dispatches) {
    id<MTLBuffer> b = [gDevice newBufferWithLength:bytes options:0];
    memset(b.contents, 0, bytes);   // from here on, the CPU uses it
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    double best = 1e9;
    for (int i = 0; i < 4; i++) @autoreleasepool {
        const uint64_t start = mach_absolute_time();
        id<MTLCommandBuffer> c = [gQueue commandBuffer];
        compute(c, ^(id<MTLComputeCommandEncoder> e) {
            const uint32_t more = 1;
            [e setBuffer:b offset:0 atIndex:0];
            [e setBytes:&more length:4 atIndex:1];
            for (int k = 0; k < dispatches; k++) dispatch(e, gAdd, 256);
        });
        commit(c);
        const double ms = (double)(mach_absolute_time() - start) * base.numer / base.denom / 1e6;
        if (ms < best) best = ms;
    }
    printf("%d small dispatches, buffer of %5zu KB: %8.2f ms, %6.1f us each\n", dispatches, bytes >> 10, best, best * 1e3 / dispatches);
}

int main(void) {
    @autoreleasepool {
        gDevice = MTLCreateSystemDefaultDevice();
        gQueue = [gDevice newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> l = [gDevice newLibraryWithSource:
            @"#include <metal_stdlib>\nusing namespace metal;\n"
             "kernel void add(device uint *a [[buffer(0)]], constant uint &more [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[i] += more; }\n"
             "kernel void copy(device uint *a [[buffer(0)]], device const uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[i] = b[i]; }\n"
             "kernel void load(texture2d<float> t [[texture(0)]], device uchar4 *o [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {"
             " o[p.y * 64 + p.x] = uchar4(round(t.read(p) * 255)); }\n"
             "struct Argument { texture2d<float> t [[id(0)]]; };\n"
             "kernel void load_argument(constant Argument &a [[buffer(0)]], device uchar4 *o [[buffer(1)]], uint2 p [[thread_position_in_grid]]) {"
             " o[p.y * 64 + p.x] = uchar4(round(a.t.read(p) * 255)); }\n"
             "struct V { float4 at [[position]]; };\n"
             "vertex V full(uint i [[vertex_id]]) { return { float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1) }; }\n"
             "fragment float4 gray(V v [[stage_in]], constant float &g [[buffer(0)]]) { return float4(g, g, g, 1); }\n"
             "fragment float4 store(V v [[stage_in]], device const uint *b [[buffer(0)]]) {"
             " return unpack_unorm4x8_to_float(b[uint(v.at.y) * 64 + uint(v.at.x)]); }\n"
            options:nil error:&error];
        id<MTLComputePipelineState> (^kernel)(NSString *) = ^id<MTLComputePipelineState>(NSString *name) {
            NSError *e = nil;
            id<MTLComputePipelineState> p = [gDevice newComputePipelineStateWithFunction:[l newFunctionWithName:name] error:&e];
            if (!p) printf("FAIL %s\n", e.description.UTF8String);
            return p;
        };
        id<MTLRenderPipelineState> (^shader)(NSString *) = ^id<MTLRenderPipelineState>(NSString *name) {
            NSError *e = nil;
            MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = [l newFunctionWithName:@"full"];
            d.fragmentFunction = [l newFunctionWithName:name];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
            id<MTLRenderPipelineState> p = [gDevice newRenderPipelineStateWithDescriptor:d error:&e];
            if (!p) printf("FAIL %s\n", e.description.UTF8String);
            return p;
        };
        if (!l) {
            printf("FAIL %s\n", error.description.UTF8String);
            return 1;
        }
        gAdd = kernel(@"add"), gCopy = kernel(@"copy"), gLoad = kernel(@"load"), gLoadArgument = kernel(@"load_argument");
        gGray = shader(@"gray"), gStore = shader(@"store");
        gArgument = [[l newFunctionWithName:@"load_argument"] newArgumentEncoderWithBufferIndex:0];
        if (!gAdd || !gCopy || !gLoad || !gLoadArgument || !gGray || !gStore || !gArgument) return 1;
        gTarget = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:SIDE height:SIDE mipmapped:NO];
        gTarget.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        gTarget.storageMode = MTLStorageModePrivate;

        for (int i = 0; i < ROUNDS; i++) @autoreleasepool {
            orders(gQueue, 77 * i + 1, true);
            promises(91 * i + 3);
            lifetime(i);
        }
        @autoreleasepool { many(); }
        // threads with queues of their own, and some that share one
        dispatch_apply(6, DISPATCH_APPLY_AUTO, ^(size_t thread) {
            id<MTLCommandQueue> queue = thread < 3 ? [gDevice newCommandQueue] : gQueue;
            for (int i = 0; i < ROUNDS / 2; i++) @autoreleasepool { orders(queue, (uint32_t)(1000 * thread + i), false); }
        });
        printf("%s: %d of %d checks failed\n", gFailed ? "FAIL" : "PASS", gFailed, gChecks);
        measure(64 << 10, 1000);
        measure(2 << 20, 1000);
        measure(64 << 20, 1000);
        return gFailed != 0;
    }
}
