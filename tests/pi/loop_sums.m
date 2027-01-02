// Sums over loops whose turns LLVM multiplies out instead of running them, with integers of 33 bits on the way. V3D has
// no such registers, so Pectin's compiler makes 64 bits of them. Compared with the same sums on the CPU.
// Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation loop_sums.m -o loop_sums
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

enum { THREADS = 1000, SUMS = 4 };

#define TEXT_(...) #__VA_ARGS__
#define TEXT(...) TEXT_(__VA_ARGS__)
#define SUM_CODE \
    uint a = 0; for (uint i = 0; i < g * k[0]; i++) a += i * k[1]; \
    int b = 0; for (int i = 0; i < (int)g - (int)k[2]; i++) b += i * (int)g + 3; \
    uint c = 7; for (uint i = 3; i < g * k[3]; i += 3) c += i * i; \
    ulong d = 0; for (uint i = 0; i < g; i++) d += (ulong)i * k[0]; \
    out[g * 4] = a; out[g * 4 + 1] = (uint)b; out[g * 4 + 2] = c; out[g * 4 + 3] = (uint)(d ^ (d >> 32));

static void sums(uint *out, const uint *k, uint g) {
    typedef unsigned long long ulong;
    SUM_CODE
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        NSError *error = nil;
        NSString *source = @"kernel void sums(device uint *out [[buffer(0)]], constant uint *k [[buffer(1)]],"
                            " uint g [[thread_position_in_grid]]) { " TEXT(SUM_CODE) " }";
        id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
        id<MTLComputePipelineState> p =
            library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"sums"] error:&error] : nil;
        if (!p) {
            printf("FAIL: %s\n", error.description.UTF8String);
            return 1;
        }
        const uint k[4] = {70001, 2654435761u, 5, 9};
        id<MTLBuffer> out = [device newBufferWithLength:THREADS * SUMS * sizeof(uint) options:0];
        id<MTLCommandBuffer> commands = [[device newCommandQueue] commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:p];
        [encoder setBuffer:out offset:0 atIndex:0];
        [encoder setBytes:k length:sizeof(k) atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(THREADS, 1, 1) threadsPerThreadgroup:MTLSizeMake(16, 1, 1)];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        const uint *got = out.contents;
        uint want[THREADS * SUMS];
        int wrong = commands.error != nil;
        for (uint g = 0; g < THREADS; g++) {
            sums(want, k, g);
            for (int i = 0; i < SUMS; i++)
                if (got[g * SUMS + i] != want[g * SUMS + i] && wrong++ < 5)
                    printf("thread %u, sum %d: %u instead of %u\n", g, i, got[g * SUMS + i], want[g * SUMS + i]);
        }
        printf("%s: %d of %d values wrong\n", wrong ? "FAIL" : "PASS", wrong, THREADS * SUMS);
        return wrong != 0;
    }
}
