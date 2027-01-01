// Division of 32-bit integers, which GPUs without an instruction for it put together from other ones. For two billion
// pairs, mostly next to a multiple of the divisor, where a quotient that is slightly off shows: quotient * divisor +
// remainder has to be the number again, and the remainder less than the divisor. Only the right answer fits both.
// Then a million random pairs, and all pairs of numbers around the powers of two, compared with the CPU.
// No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation division.m -o division
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

static NSString *const source = @"#include <metal_stdlib>\nusing namespace metal;\n"
    // "zero" comes from a buffer, so that the compiler can't shorten the check. The largest number comes from it too:
    // as a constant, Apple's compiler divides it wrongly (4294967295 / 3 = 1431655807, macOS 27.2).
    "static uint unsigned_wrong(uint n, uint d, uint zero) { uint q = n / d ^ zero, r = n % d ^ zero;\n"
    "    return r >= d || q > n || mulhi(q, d) != 0 || q * d + r != n; }\n"
    "static uint signed_wrong(int n, int d, int zero) { int q = n / d ^ zero, r = n % d ^ zero;\n"
    "    return abs(r) >= abs(d) || (r != 0 && (r < 0) != (n < 0)) || q * d + r != n || (q != 0 && (q < 0) != ((n < 0) != (d < 0))); }\n"
    "static uint mix(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ x >> 16; }\n"
    "kernel void check(device atomic_uint *wrong [[buffer(0)]], constant uint2 &round [[buffer(1)]], device uint *first [[buffer(2)]], uint g [[thread_position_in_grid]]) {\n"
    "    const uint zero = round.y, a = mix(g + round.x * 0x9e3779b9u), b = mix(a + 1), kind = round.x % 4;\n"
    // every 24-bit divisor, the same with more bits behind them, small ones, and any
    "    uint d = kind == 0 ? g + 1 : kind == 1 ? (g | 0x800000u) << (1 + b % 8) | (b >> 8 & ((2u << b % 8) - 1)) : kind == 2 ? 1 + (g & 0xffff) : a >> b % 32;\n"
    "    d = max(d, 1u); uint bad = 0;\n"
    "    const uint all = zero - 1, most = all / d, some = b % most + (most == 1), few = 1 + (b >> 20) % most;\n"
    "    const uint n[8] = {all, most * d, most * d - 1, some * d, some * d - 1, few * d + (d >> 1), a * d + b, b >> a % 32};\n"
    "    for (uint i = 0; i < 8; i++) { bad += unsigned_wrong(n[i], d, zero);\n"
    "        const int sn = int(n[i]), sd = (i ^ g) & 1 ? int(d) : -int(d); if (!(sn == INT_MIN && sd == -1) && sd != 0) bad += signed_wrong(sn, sd, int(zero)); }\n"
    "    if (bad && atomic_fetch_add_explicit(wrong, bad, memory_order_relaxed) == 0) { first[0] = d; first[1] = round.x; }\n}\n"
    "kernel void divide(device const uint2 *in [[buffer(0)]], device uint4 *out [[buffer(1)]], uint g [[thread_position_in_grid]]) {\n"
    "    const uint n = in[g].x, d = in[g].y; out[g] = uint4(n / d, n % d, uint(int(n) / int(d)), uint(int(n) % int(d)));\n}\n";

// Compares n / d and n % d with the CPU for both kinds of numbers. Returns how many pairs differ, or -1.
static int compare(id<MTLDevice> device, id<MTLCommandQueue> queue, id<MTLLibrary> library) {
    enum { RANDOM = 1 << 20, NEAR = 3 };
    uint32_t edge[32 * (2 * NEAR + 1)];
    unsigned edges = 0;
    for (int bit = 0; bit < 32; bit++)
        for (int near = -NEAR; near <= NEAR; near++) edge[edges++] = (1u << bit) + (unsigned)near;
    const unsigned count = RANDOM + edges * edges;
    id<MTLBuffer> in = [device newBufferWithLength:count * 8ul options:0], out = [device newBufferWithLength:count * 16ul options:0];
    uint32_t(*pair)[2] = in.contents, (*got)[4] = out.contents;
    for (unsigned i = 0; i < count; i++) {
        pair[i][0] = i < RANDOM ? arc4random() >> (i % 32) : edge[(i - RANDOM) / edges];
        pair[i][1] = i < RANDOM ? arc4random() >> (i / 32 % 32) : edge[(i - RANDOM) % edges];
        // undefined: division by zero, and the lowest number by -1
        if (!pair[i][1] || (pair[i][0] == 0x80000000u && pair[i][1] == 0xffffffffu)) pair[i][1] = 1;
    }
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:[device newComputePipelineStateWithFunction:[library newFunctionWithName:@"divide"] error:nil]];
    [encoder setBuffer:in offset:0 atIndex:0];
    [encoder setBuffer:out offset:0 atIndex:1];
    [encoder dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    if (commands.error) return -1;
    int differ = 0;
    for (unsigned i = 0; i < count; i++) {
        const uint32_t n = pair[i][0], d = pair[i][1];
        const int32_t sn = (int32_t)n, sd = (int32_t)d;
        const uint32_t want[4] = {n / d, n % d, (uint32_t)(sn / sd), (uint32_t)(sn % sd)};
        if (!memcmp(want, got[i], sizeof(want))) continue;
        if (!differ++) printf("%u and %u: %u %u %d %d\n", n, d, got[i][0], got[i][1], (int)got[i][2], (int)got[i][3]);
    }
    printf("compared %u pairs with the CPU, %d differ\n", count, differ);
    return differ;
}

int main(void) {
    @autoreleasepool {
        enum { THREADS = 1 << 24, ROUNDS = 8 };
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [device newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
        id<MTLComputePipelineState> p =
            library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"check"] error:&error] : nil;
        if (!p) {
            printf("FAIL: %s\n", error.description.UTF8String);
            return 1;
        }
        id<MTLBuffer> wrong = [device newBufferWithLength:4 options:0], first = [device newBufferWithLength:8 options:0];
        int failed = 0;
        double seconds = 0;
        for (unsigned round = 0; round < ROUNDS; round++) {
            const unsigned n[2] = {round, 0};
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
            [encoder setComputePipelineState:p];
            [encoder setBuffer:wrong offset:0 atIndex:0];
            [encoder setBytes:n length:sizeof(n) atIndex:1];
            [encoder setBuffer:first offset:0 atIndex:2];
            [encoder dispatchThreads:MTLSizeMake(THREADS, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [encoder endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            failed |= commands.error != nil;
            seconds += commands.GPUEndTime - commands.GPUStartTime;
        }
        failed |= compare(device, queue, library) != 0;
        const unsigned bad = *(unsigned *)wrong.contents, *at = first.contents;
        if (bad) printf("first with divisor %u in round %u\n", at[0], at[1]);
        printf("%s: %u of %llu divisions wrong, %.1f s\n", bad || failed ? "FAIL" : "PASS", bad, 16ull * THREADS * ROUNDS, seconds);
        return bad || failed;
    }
}
