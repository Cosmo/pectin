// What an app sees when a compute job or a sync of the caches fails: its command buffer reports the error, no later
// compute job, copy or fill of it runs, and the next command buffer works. Each of these calls fails once.
// clang -O2 -dynamiclib -install_name @loader_path/failed_jobs.dylib -framework IOKit failed_jobs_driver.c -o failed_jobs.dylib
// clang -O2 -fobjc-arc -framework Metal -framework Foundation failed_jobs.m failed_jobs.dylib -o failed_jobs
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdatomic.h>
#include <stdio.h>

extern _Atomic int watching, calls[2], jobs_after;
extern void watch(int kind, int call);

enum { N = 1024, TRIES = 24 };   // at most so many calls of each kind fail in turn
typedef bool (^Check)(void);

static id<MTLDevice> gDevice;
static id<MTLCommandQueue> gQueue;
static id<MTLComputePipelineState> gAdd, gAddFew, gSum, gSize, gAddArgument, gWrite, gSample;
static id<MTLArgumentEncoder> gArgument;
static int gChecks, gFailed;

static void check(bool right, NSString *what) {
    gChecks++;
    if (!right && ++gFailed <= 20) printf("FAIL %s\n", what.UTF8String);
}

// The first write of the CPU to a new buffer syncs it too, but is no work of the command buffer.
static id<MTLBuffer> buffer(NSUInteger words, uint32_t value) {
    const int was = watching;
    watching = 0;
    id<MTLBuffer> b = [gDevice newBufferWithLength:words * 4 options:0];
    memset_pattern4(b.contents, &value, words * 4);
    watching = was;
    return b;
}

static bool holds(id<MTLBuffer> b, uint32_t value) {
    for (int i = 0; i < N; i++)
        if (((const uint32_t *)b.contents)[i] != value) return false;
    return true;
}

static void dispatch(id<MTLComputeCommandEncoder> e, id<MTLComputePipelineState> p) {
    [e setComputePipelineState:p];
    [e dispatchThreads:MTLSizeMake(N, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
}

static void add(id<MTLComputeCommandEncoder> e, id<MTLBuffer> b, uint32_t more) {
    [e setBuffer:b offset:0 atIndex:0];
    [e setBytes:&more length:4 atIndex:1];
    dispatch(e, gAdd);
}

static void sum(id<MTLComputeCommandEncoder> e, id<MTLBuffer> to, id<MTLBuffer> from) {
    [e setBuffer:to offset:0 atIndex:0];
    [e setBuffer:from offset:0 atIndex:1];
    dispatch(e, gSum);
}

static void compute(id<MTLCommandBuffer> c, void (^work)(id<MTLComputeCommandEncoder>)) {
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    work(e);
    [e endEncoding];
}

static Check row(id<MTLCommandBuffer> c) {
    id<MTLBuffer> x = buffer(N, 1), y = buffer(N, 2), z = buffer(N, 3);
    compute(c, ^(id<MTLComputeCommandEncoder> e) { add(e, x, 5); sum(e, y, x); sum(e, z, y); add(e, x, 7); sum(e, z, x); add(e, y, 1); });
    return ^bool { return holds(x, 13) && holds(y, 9) && holds(z, 24); };
}

static Check indirect(id<MTLCommandBuffer> c) {
    id<MTLBuffer> size = buffer(N, 0), x = buffer(N, 1);
    compute(c, ^(id<MTLComputeCommandEncoder> e) {
        const uint32_t groups = N / 64, more = 4;
        [e setComputePipelineState:gSize];
        [e setBuffer:size offset:0 atIndex:0];
        [e setBytes:&groups length:4 atIndex:1];
        [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [e setComputePipelineState:gAdd];
        [e setBuffer:x offset:0 atIndex:0];
        [e setBytes:&more length:4 atIndex:1];
        [e dispatchThreadgroupsWithIndirectBuffer:size indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        add(e, x, 3);
    });
    return ^bool { return holds(x, 8); };
}

static Check blits(id<MTLCommandBuffer> c) {
    id<MTLBuffer> x = buffer(N, 1), y = buffer(N, 0), z = buffer(N, 0);
    compute(c, ^(id<MTLComputeCommandEncoder> e) { add(e, x, 5); });
    id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e copyFromBuffer:x sourceOffset:0 toBuffer:y destinationOffset:0 size:N * 4];
    [e fillBuffer:z range:NSMakeRange(0, N * 4) value:1];
    [e fillBuffer:z range:NSMakeRange(1, 1000) value:1];
    [e endEncoding];
    compute(c, ^(id<MTLComputeCommandEncoder> e) { add(e, y, 2); sum(e, z, y); });
    return ^bool { return holds(x, 6) && holds(y, 8) && holds(z, 0x01010109); };
}

static Check argument(id<MTLCommandBuffer> c) {
    id<MTLBuffer> x = buffer(N, 1), arguments = buffer(N, 0);
    const int was = watching;
    watching = 0;
    [gArgument setArgumentBuffer:arguments offset:0];
    [gArgument setBuffer:x offset:0 atIndex:0];
    watching = was;
    compute(c, ^(id<MTLComputeCommandEncoder> e) {
        const uint32_t more = 5;
        add(e, x, 1);
        [e setBuffer:arguments offset:0 atIndex:0];
        [e setBytes:&more length:4 atIndex:1];
        [e useResource:x usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        for (int i = 0; i < 3; i++) dispatch(e, gAddArgument);
    });
    return ^bool { return holds(x, 17); };
}

static Check mipmaps(id<MTLCommandBuffer> c) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:64 height:64 mipmapped:YES];
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    id<MTLTexture> t = [gDevice newTextureWithDescriptor:d];
    id<MTLBuffer> x = buffer(N, 0);
    compute(c, ^(id<MTLComputeCommandEncoder> e) {
        [e setComputePipelineState:gWrite];
        [e setTexture:t atIndex:0];
        [e dispatchThreads:MTLSizeMake(64, 64, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    });
    id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    [e generateMipmapsForTexture:t];
    [e endEncoding];
    compute(c, ^(id<MTLComputeCommandEncoder> e) {
        [e setComputePipelineState:gSample];
        [e setTexture:t atIndex:0];
        [e setBuffer:x offset:0 atIndex:0];
        [e dispatchThreads:MTLSizeMake(32, 32, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    });
    return ^bool { return holds(x, ~0u); };
}

static Check large(id<MTLCommandBuffer> c) {   // several cores sync a buffer of this size
    id<MTLBuffer> x = buffer(2 << 20, 1);
    compute(c, ^(id<MTLComputeCommandEncoder> e) { add(e, x, 5); add(e, x, 6); });
    return ^bool { return holds(x, 12) && ((const uint32_t *)x.contents)[N] == 1; };
}

static void run(NSString *name, Check (*encode)(id<MTLCommandBuffer>)) {
    for (int i = 0; i < 3; i++) @autoreleasepool {
        watch(0, 0);
        id<MTLCommandBuffer> c = [gQueue commandBuffer];
        Check right = encode(c);
        [c commit];
        [c waitUntilCompleted];
        watching = 0;
        check(!c.error && right(), [name stringByAppendingString:@", nothing fails"]);
    }
    const int counts[2] = {calls[0], calls[1]};
    for (int kind = 0; kind < 2; kind++)
        for (int call = 1; call <= counts[kind]; call += (counts[kind] + TRIES - 1) / TRIES) @autoreleasepool {
            NSString *what = [NSString stringWithFormat:@"%@, %@ %d of %d fails", name, kind ? @"job" : @"sync", call, counts[kind]];
            watch(kind, call);
            id<MTLCommandBuffer> c = [gQueue commandBuffer];
            (void)encode(c);
            [c commit];
            [c waitUntilCompleted];
            watching = 0;
            if (calls[kind] < call) continue;   // jobs are cut by how long the last ones took, so there can be fewer
            check(c.status == MTLCommandBufferStatusError && c.error, [what stringByAppendingString:@": no error"]);
            check(!jobs_after, [what stringByAppendingFormat:@": %d jobs ran after it", jobs_after]);
            c = [gQueue commandBuffer];
            Check right = encode(c);
            [c commit];
            [c waitUntilCompleted];
            check(!c.error && right(), [what stringByAppendingString:@": the next command buffer is wrong"]);
        }
    printf("%-36s %3d syncs, %3d jobs\n", name.UTF8String, counts[0], counts[1]);
}

int main(void) {
    @autoreleasepool {
        gDevice = MTLCreateSystemDefaultDevice();
        gQueue = [gDevice newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> l = [gDevice newLibraryWithSource:
            @"#include <metal_stdlib>\nusing namespace metal;\n"
             "kernel void add(device uint *a [[buffer(0)]], constant uint &more [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[i] += more; }\n"
             "kernel void sum(device uint *a [[buffer(0)]], device const uint *b [[buffer(1)]], uint i [[thread_position_in_grid]]) { a[i] += b[i]; }\n"
             "kernel void size(device uint *a [[buffer(0)]], constant uint &n [[buffer(1)]]) { a[0] = n; a[1] = a[2] = 1; }\n"
             "struct Argument { device uint *a [[id(0)]]; };\n"
             "kernel void add_argument(constant Argument &b [[buffer(0)]], constant uint &more [[buffer(1)]],"
             " uint i [[thread_position_in_grid]]) { b.a[i] += more; }\n"
             "kernel void write(texture2d<float, access::write> t [[texture(0)]], uint2 p [[thread_position_in_grid]]) { t.write(1, p); }\n"
             "kernel void sample(texture2d<float> t [[texture(0)]], device uchar4 *o [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {"
             " constexpr sampler s(filter::linear, mip_filter::linear);"
             " o[p.y * 32 + p.x] = uchar4(round(t.sample(s, (float2(p) + 0.5) / 32, level(1)) * 255)); }\n"
            options:nil error:&error];
        id<MTLComputePipelineState> (^kernel)(NSString *, int) = ^id<MTLComputePipelineState>(NSString *name, int most) {
            NSError *e = nil;
            MTLComputePipelineDescriptor *d = [MTLComputePipelineDescriptor new];
            d.computeFunction = [l newFunctionWithName:name];
            if (most) d.maxTotalThreadsPerThreadgroup = most;
            id<MTLComputePipelineState> p = [gDevice newComputePipelineStateWithDescriptor:d options:0 reflection:nil error:&e];
            if (!p) printf("FAIL %s\n", e.description.UTF8String);
            return p;
        };
        if (!l) {
            printf("FAIL %s\n", error.description.UTF8String);
            return 1;
        }
        gAdd = kernel(@"add", 0), gAddFew = kernel(@"add", 32), gSum = kernel(@"sum", 0), gSize = kernel(@"size", 0);
        gAddArgument = kernel(@"add_argument", 0), gWrite = kernel(@"write", 0), gSample = kernel(@"sample", 0);
        gArgument = [[l newFunctionWithName:@"add_argument"] newArgumentEncoderWithBufferIndex:0];
        if (!gAdd || !gAddFew || !gSum || !gSize || !gAddArgument || !gWrite || !gSample || !gArgument) return 1;
        freopen("/dev/null", "w", stderr);   // the driver reports each failure
        run(@"dispatches in a row", row);
        run(@"an indirect dispatch", indirect);
        run(@"copies and fills between dispatches", blits);
        run(@"an argument buffer", argument);
        run(@"mipmaps and sampling", mipmaps);
        run(@"a large buffer", large);

        // refused before it gets to the GPU, here for too many threads: the others still run
        id<MTLBuffer> x = buffer(N, 1);
        id<MTLCommandBuffer> c = [gQueue commandBuffer];
        compute(c, ^(id<MTLComputeCommandEncoder> e) {
            const uint32_t more = 100;
            add(e, x, 5);
            [e setBytes:&more length:4 atIndex:1];
            dispatch(e, gAddFew);
            add(e, x, 6);
        });
        [c commit];
        [c waitUntilCompleted];
        check(c.error && holds(x, 12), @"a dispatch that is refused");
        printf("%s: %d of %d checks failed\n", gFailed ? "FAIL" : "PASS", gFailed, gChecks);
        return gFailed != 0;
    }
}
