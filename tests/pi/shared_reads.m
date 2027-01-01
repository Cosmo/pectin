// Reads of threadgroup memory that are the same in all lanes of the GPU, and reads next to writes: Pectin's compiler
// fetches such values once, and several at a time. Here the addresses have gaps, go backwards, depend on branches and on
// loops that run for a different number of turns in each thread, and something is written in between. Compared with
// the same code on the CPU.
// Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation shared_reads.m -o shared_reads
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

enum { WORDS = 4096, VALUES = 12, GROUPS = 9 };

#define TEXT_(...) #__VA_ARGS__
#define TEXT(...) TEXT_(__VA_ARGS__)
// T(i): word i of the threadgroup memory. X, Y: the thread's place in its group. N: turns, from a buffer
#define ROWS for (uint k = 0; k < 16; k++) for (uint r = 0; r < 8; r++) s = s * 31 + T((Y * 8 + r) * 32 + k);
#define TURNS for (uint k = 0; k < N; k++) for (uint r = 0; r < 4; r++) s = s * 31 + T((Y * 4 + r) * 64 + k) * T(k * 32 + X);
#define GAPS s = T(Y * 32) + 3 * T(Y * 32 + 1) + 5 * T(Y * 32 + 5) + 7 * T(Y * 32 + 6) + 9 * T(Y * 32 + 9) + 11 * T(Y * 32 + 20) \
    + 13 * T(Y * 32 + 33) + 17 * T(Y * 32 + 34) + 19 * T(Y * 32 + 300);
#define BACKWARDS for (uint k = 0; k < 24; k++) s = s * 7 + T(Y * 32 + 200 - k * 3);
#define BRANCH if (X & 3) s = T(Y * 32 + 5) + 3 * T(Y * 32 + 6) + 5 * T(Y * 32 + 7); else s = T(Y * 32 + 8) ^ T(Y * 32 + 9);
#define UNEVEN for (uint k = 0; k < X % 7; k++) s = s * 5 + T(Y * 16 + k) + T(Y * 16 + k + 1); s += T(Y * 16 + X % 7) ^ T(Y * 16) ^ T(Y * 16 + 1);
#define LEAVES for (uint k = 0; k < 20; k++) { s = s * 3 + T(Y * 32 + k) + T(Y * 32 + k + 1); if ((s >> 8) % 11 == X % 11) break; }
#define TABLE for (uint k = 0; k < 8; k++) s = s * 3 + T(table[Y] + k) + T(table[Y + k]);
#define CODE(OUT, AT) { uint s = 0; ROWS OUT[AT] = s; } { uint s = 0; TURNS OUT[AT + 1] = s; } { uint s = 0; GAPS OUT[AT + 2] = s; } \
    { uint s = 0; BACKWARDS OUT[AT + 3] = s; } { uint s = 0; BRANCH OUT[AT + 4] = s; } { uint s = 0; UNEVEN OUT[AT + 5] = s; } \
    { uint s = 0; LEAVES OUT[AT + 6] = s; } { uint s = 0; TABLE OUT[AT + 7] = s; }

static unsigned first(unsigned i) { return i * 2654435761u ^ i >> 3; }
static unsigned second(unsigned i) { return i * 40503u + 77; }

static NSString *const source = @"#include <metal_stdlib>\nusing namespace metal;\n"
    "#define T(i) t[i]\n#define N n.x\n#define X l.x\n#define Y l.y\n"
    "#define ARGS device uint *out [[buffer(0)]], constant uint2 &n [[buffer(1)]], constant uint *table [[buffer(2)]], "
    "threadgroup uint *t [[threadgroup(0)]], uint2 l [[thread_position_in_threadgroup]], uint me [[thread_index_in_threadgroup]], "
    "uint2 wg [[threadgroup_position_in_grid]], uint2 size [[threads_per_threadgroup]]\n"
    "#define FILL(f) threadgroup_barrier(mem_flags::mem_threadgroup); for (uint i = me; i < 4096; i += size.x * size.y) t[i] = f; "
    "threadgroup_barrier(mem_flags::mem_threadgroup);\n"
    "kernel void same(ARGS) { const uint at = (wg.x * size.x * size.y + me) * 12; FILL(i * 2654435761u ^ i >> 3) " TEXT(CODE(out, at))
    // the same words before and after all of them changed
    " uint s = t[l.y * 32] + 3 * t[l.y * 32 + 1]; FILL(i * 40503u + 77) s = s * 5 + t[l.y * 32] + 3 * t[l.y * 32 + 1]; out[at + 8] = s;"
    // vectors
    " threadgroup const uint4 *v = (threadgroup const uint4 *)t; uint4 w = v[l.y] * 3 + v[l.y + 1]; uint3 x = v[l.y + 5].xyz;"
    " out[at + 9] = w.x ^ w.y * 3 ^ w.z * 5 ^ w.w * 7 ^ x.x * 9 ^ x.y * 11 ^ x.z * 13;"
    // each value needs the one that the same thread just wrote
    " const uint mine = me * 8; FILL(0) for (uint i = 0; i < 8; i++) t[mine + i] = (i ? t[mine + i - 1] * 3 : 1) + table[i]; out[at + 10] = t[mine + 7]; }\n"
    "kernel void chain(device uint *out [[buffer(0)]], constant uint *table [[buffer(2)]], uint g [[thread_position_in_grid]]) "
    "{ for (uint i = 0; i < 8; i++) out[g * 8 + i] = (i ? out[g * 8 + i - 1] * 3 : g) + table[i]; }\n";

int main(void) {
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [device newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
        id<MTLComputePipelineState> same = nil, chain = nil;
        if (library) same = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"same"] error:&error];
        if (same) chain = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"chain"] error:&error];
        if (!chain) {
            printf("FAIL: %s\n", error.description.UTF8String);
            return 1;
        }
        const unsigned n[2] = {13, 0}, shapes[][2] = {{32, 4}, {16, 8}, {64, 2}, {8, 16}, {24, 4}, {20, 3}, {128, 1}};
        unsigned table[32], wrong = 0, all = 0;
        for (unsigned i = 0; i < 32; i++) table[i] = i * 97 % 1000;
        for (unsigned shape = 0; shape < sizeof(shapes) / sizeof(shapes[0]); shape++) {
            const unsigned W = shapes[shape][0], H = shapes[shape][1];
            id<MTLBuffer> out = [device newBufferWithLength:GROUPS * W * H * VALUES * 4 options:0];
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
            [encoder setComputePipelineState:same];
            [encoder setBuffer:out offset:0 atIndex:0];
            [encoder setBytes:n length:sizeof(n) atIndex:1];
            [encoder setBytes:table length:sizeof(table) atIndex:2];
            [encoder setThreadgroupMemoryLength:WORDS * 4 atIndex:0];
            [encoder dispatchThreadgroups:MTLSizeMake(GROUPS, 1, 1) threadsPerThreadgroup:MTLSizeMake(W, H, 1)];
            [encoder endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            wrong += commands.error != nil;
            const unsigned *got = out.contents;
            for (unsigned i = 0; i < GROUPS * W * H; i++) {
                const unsigned me = i % (W * H), X = me % W, Y = me / W, N = n[0];
                unsigned want[VALUES] = {0}, v[4];
                typedef unsigned uint;
#define T(i) first(i)
                CODE(want, 0)
                want[8] = (first(Y * 32) + 3 * first(Y * 32 + 1)) * 5 + second(Y * 32) + 3 * second(Y * 32 + 1);
                for (int c = 0; c < 4; c++) v[c] = second(Y * 4 + c) * 3 + second(Y * 4 + 4 + c);
                want[9] = v[0] ^ v[1] * 3 ^ v[2] * 5 ^ v[3] * 7 ^ second(Y * 4 + 20) * 9 ^ second(Y * 4 + 21) * 11 ^ second(Y * 4 + 22) * 13;
                want[10] = 1;
                for (int k = 0; k < 8; k++) want[10] = (k ? want[10] * 3 : 1) + table[k];
                for (int c = 0; c < VALUES - 1; c++, all++)
                    if (got[i * VALUES + c] != want[c] && wrong++ < 8)
                        printf("%u x %u, thread %u, value %d: %u instead of %u\n", W, H, i, c, got[i * VALUES + c], want[c]);
            }
        }
        id<MTLBuffer> chained = [device newBufferWithLength:1000 * 8 * 4 options:0];
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:chain];
        [encoder setBuffer:chained offset:0 atIndex:0];
        [encoder setBytes:table length:sizeof(table) atIndex:2];
        [encoder dispatchThreads:MTLSizeMake(1000, 1, 1) threadsPerThreadgroup:MTLSizeMake(16, 1, 1)];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        wrong += commands.error != nil;
        for (unsigned g = 0; g < 1000; g++)
            for (unsigned i = 0, want = g; i < 8; i++, all++) {
                want = (i ? want * 3 : g) + table[i];
                if (((unsigned *)chained.contents)[g * 8 + i] != want && wrong++ < 8) printf("buffer, thread %u, value %u\n", g, i);
            }
        printf("%s: %u of %u values wrong\n", wrong ? "FAIL" : "PASS", wrong, all);
        return wrong != 0;
    }
}
