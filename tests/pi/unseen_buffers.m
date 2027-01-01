// Shared buffers that the CPU asks for late or never. Pectin maps a buffer for the CPU at the first look, and cleans
// no caches for it before that. New buffers have to be empty, the first look has to show what the GPU wrote, and the
// GPU has to see what the CPU writes from then on. Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation unseen_buffers.m -o unseen_buffers
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

static id<MTLCommandQueue> gQueue;
static id<MTLComputePipelineState> gAdd, gSize;
static int gFailed;

static id<MTLBuffer> buffer(size_t bytes) { return [gQueue.device newBufferWithLength:bytes options:0]; }

static void add(id<MTLComputeCommandEncoder> e, id<MTLBuffer> in, id<MTLBuffer> out, uint n, uint more) {
    [e setComputePipelineState:gAdd];
    [e setBuffer:in offset:0 atIndex:0];
    [e setBuffer:out offset:0 atIndex:1];
    [e setBytes:&more length:4 atIndex:2];
    [e dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
}

static void compute(void (^work)(id<MTLComputeCommandEncoder>)) {
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    work(e);
    [e endEncoding];
    [c commit];
    [c waitUntilCompleted];
    gFailed += c.error != nil;
}

static void check(const char *what, id<MTLBuffer> b, uint n, uint first, uint step) {
    const uint *got = b.contents;
    uint wrong = 0;
    for (uint i = 0; i < n; i++)
        wrong += got[i] != first + i * step;
    if (wrong)
        printf("FAIL %s, %u values: %u wrong\n", what, n, wrong);
    gFailed += wrong != 0;
}

static void round_of(uint n) {
    id<MTLBuffer> in = buffer(n * 4), middle = buffer(n * 4), out = buffer(n * 4), empty = buffer(n * 4);
    for (uint i = 0; i < n; i++)
        ((uint *)in.contents)[i] = i;
    compute(^(id<MTLComputeCommandEncoder> e) {
        add(e, in, middle, n, 5);
        add(e, middle, out, n, 7);
    });
    check("two kernels", out, n, 12, 1);
    check("the buffer between them", middle, n, 5, 1);
    for (uint i = 0; i < n; i++)
        ((uint *)middle.contents)[i] = 3 * i;
    compute(^(id<MTLComputeCommandEncoder> e) { add(e, middle, out, n, 1); });
    check("written by the CPU after the first look", out, n, 1, 3);
    compute(^(id<MTLComputeCommandEncoder> e) { add(e, empty, out, n, 9); });
    check("a new buffer, read by the GPU", out, n, 9, 0);
    check("a new buffer, read by the CPU", buffer(n * 4), n, 0, 0);

    id<MTLBuffer> copied = buffer(n * 4), filled = buffer(n * 4);
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [c blitCommandEncoder];
    [blit copyFromBuffer:middle sourceOffset:0 toBuffer:copied destinationOffset:0 size:n * 4];
    [blit fillBuffer:filled range:NSMakeRange(0, n * 4) value:0x11];
    [blit endEncoding];
    [c commit];
    check("looked at while the copy can still run", copied, 0, 0, 0);
    [c waitUntilCompleted];
    check("a copy", copied, n, 0, 3);
    check("a fill", filled, n, 0x11111111, 0);

    // the driver itself reads the size of the grid that the GPU wrote
    id<MTLBuffer> size = buffer(12), part = buffer(n * 4);
    compute(^(id<MTLComputeCommandEncoder> e) {
        const uint groups = n / 64;
        [e setComputePipelineState:gSize];
        [e setBuffer:size offset:0 atIndex:0];
        [e setBytes:&groups length:4 atIndex:1];
        [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        add(e, middle, part, 64, 2);
        [e dispatchThreadgroupsWithIndirectBuffer:size indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    });
    check("a grid that the GPU wrote", part, n / 64 * 64, 2, 3);
}

int main(void) {
    @autoreleasepool {
        gQueue = [MTLCreateSystemDefaultDevice() newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> l = [gQueue.device newLibraryWithSource:
            @"kernel void add(device const uint *in [[buffer(0)]], device uint *out [[buffer(1)]], constant uint &more [[buffer(2)]],"
             " uint i [[thread_position_in_grid]]) { out[i] = in[i] + more; }\n"
             "kernel void size(device uint *out [[buffer(0)]], constant uint &n [[buffer(1)]]) { out[0] = n; out[1] = out[2] = 1; }\n"
            options:nil error:&error];
        if (l) {
            gAdd = [gQueue.device newComputePipelineStateWithFunction:[l newFunctionWithName:@"add"] error:&error];
            gSize = [gQueue.device newComputePipelineStateWithFunction:[l newFunctionWithName:@"size"] error:&error];
        }
        if (!gAdd || !gSize) {
            printf("FAIL: %s\n", error.description.UTF8String);
            return 1;
        }
        // small, more than one page, and large enough for several cores to clean
        const uint counts[] = {64, 5000, 1u << 20};
        for (int again = 0; again < 20; again++)
            for (int i = 0; i < 3; i++)
                @autoreleasepool { round_of(counts[i]); }
        printf("%s: %d checks failed\n", gFailed ? "FAIL" : "PASS", gFailed);
        return gFailed != 0;
    }
}
