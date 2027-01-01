// Compute kernels against the same code on the CPU, where Pectin's compiler takes short cuts on V3D: dispatchThreads
// with grids that cut the last groups (whole groups run without a test against the grid), comparisons joined by && and
// || (one flag for all of them), loops that end with a break (one jump instead of two), and loops that only some of 16
// threads run, but all of them in the same way. Some of these start after the last thread left the loop around them.
// Loops that walk through buffers (four turns at once, and up to four values per read) run with every count from 1 to
// 17 and at every alignment. One kernel gets the same buffer as its input and its output.
// Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation compute_shapes.m -o compute_shapes
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <math.h>
#include <stdio.h>
typedef uint32_t uint;

enum { THREADS = 65536, GUARD = 4096 };                   // GUARD: words behind the grid that must stay 0

// Both bodies run on the GPU and here. i and u are four integers, signed and unsigned, f four floats, limit 8 numbers
// that are the same for all threads. The result is in r and s.
#define COMPARISONS \
    if (i[0] < i[1] && i[2] >= i[3]) r |= 1; \
    if (u[0] < u[1] || u[2] > u[3]) r |= 2; \
    if (f[0] < f[1] && f[2] >= f[3]) r |= 4; \
    if (f[0] == f[1] || f[2] != f[3]) r |= 8; \
    if (f[1] <= f[2] || i[0] == i[3] || u[1] <= u[2]) r |= 16; \
    if (f[3] != f[0] && i[1] != i[2] && u[3] >= u[0]) r |= 32; \
    if (i[0] <= i[1] && u[1] < u[2] && f[2] > f[3] && f[0] != f[3]) r |= 64; \
    if (i[3] > i[1] || u[0] == u[2] || f[2] < f[0] || f[1] >= f[3]) r |= 128; \
    if ((f[0] < f[2] && i[1] >= i[0]) || u[3] != u[1]) r |= 256; \
    if ((u[2] >= u[3] || f[1] > f[0]) && i[2] < i[0]) r |= 512; \
    s += i[0] >= 0 && i[1] >= 0 && i[0] < limit[6] && i[1] < limit[7] ? 3 : 5; \
    s += f[0] > f[1] || f[1] > f[2] || f[2] > f[3] ? 16 : 32; \
    s += !(f[0] >= f[1] && f[2] <= f[3]) ? 64 : 128;

#define LOOPS \
    for (int y = -limit[0]; y <= limit[0]; ++y) \
        for (int x = -limit[1]; x <= limit[1]; ++x) { r += u[0] * x + y * u[1]; s ^= r * 31; } \
    for (int k = 0; k < limit[2]; ++k) { r = r * 3 + k; if (k == limit[3]) break; s += r; } \
    { int k = 0; uint t = u[0]; do { t = t * 5 + k; k += 2; } while (k < limit[4]); r ^= t; } \
    { uint a = 1, b = 2; for (int k = 0; k < limit[5]; ++k) { uint t = a; a = b + k; b = t; } s += a * 7 + b; } \
    for (int k = 0; k < (i[1] & 7); ++k) { \
        for (int j = 0; j < limit[1]; ++j) r = (r ^ (r >> 3)) + j * k + u[2]; \
        if ((r & 15) == 3) break; \
    } \
    for (int k = 0; k < limit[2]; ++k) { \
        if (k == limit[3] - 1) continue; \
        s = s * 9 + k; \
        for (int j = k; j < limit[2]; ++j) { s ^= j; if (j == limit[1]) break; } \
    }

#define EARLY_RETURN \
    if (i[2] > 0) { \
        if (i[3] != 1) { \
            LOOPS \
            for (int k = 0; k < (i[1] & 7) + 1; ++k) { \
                if (limit[3] == 3) { \
                    r += k; \
                    for (int j = 0; j < limit[2]; ++j) { \
                        s = s * 3 + j; \
                        if (j == limit[1]) break; \
                        if (limit[0] == 1) continue; \
                        s ^= 7; \
                    } \
                } else r ^= 5 * k; \
                if (limit[4] > 4) { if (k == 2) continue; r = r * 7 + 1; } \
                if (limit[5] == 5) { s += k; if (k > limit[0]) break; } \
                if (limit[0] == 2) break; \
                r += s; \
            } \
            for (int k = 0; k < limit[2]; ++k) { \
                if ((i[0] & 1) == (k & 1)) s = s * 5 + k; \
                if (k == limit[3]) break; \
                if ((r & 7) < 4) for (int j = 0; j < limit[1]; ++j) r = r * 3 + j; \
            } \
            for (int k = 0; k < 9; ++k) { \
                for (int j = 0; j < limit[1]; ++j) r = r * 3 + j; \
                if (k == (i[1] & 7)) break; \
                for (int j = 0; j < limit[2]; ++j) { s = s * 5 + r; if (j == limit[3]) { r += s; break; } } \
            } \
        } else s = 9; \
        r += 3; \
    } else { \
        for (int k = 0; k < limit[2]; ++k) { r = r * 3 + u[0] + k; if (k == limit[1]) break; } \
        if (limit[0] == 1) s = r * 3; else s = r + 1; \
    }

// Several values that depend on one comparison
#define SELECTS \
    float p = (float)(i[0] & 7), q = (float)(i[1] & 7); uint a = u[2], b = u[3]; \
    if (i[0] < i[1]) { r += a; s ^= b * 3; a -= 5; b <<= 2; } \
    if (u[0] > u[3]) { p += q; q = p * 3; r ^= b; } \
    if (f[0] < f[1]) { p = q - p; s += a; } else { q += 2; b = ~a; } \
    for (int k = 0; k < 6; ++k) { \
        const int more = (r & 15) > (uint)k; \
        r = more ? r + b : r ^ s; s = more ? a : s - r; q = more ? q + 1 : q; a = more ? a & b : a * 3; \
    } \
    s = s * 7 + a + b * 3 + (uint)(int)(p * 4 + q);

// Arrays of a thread: a stack, bytes and 16-bit numbers, and one in a function that a loop calls
#define DEEP \
    uint a[20]; \
    for (uint k = 0; k < 20; ++k) a[k] = v * (k + 3); \
    for (uint k = 0; k < (n & 15); ++k) a[(v >> k) % 20] ^= a[k] + k; \
    return a[v % 20] + a[n % 20];
#define ARRAYS \
    uint stack[32]; uchar bytes[40]; ushort shorts[24]; int top = 1; \
    for (uint k = 0; k < 40; ++k) bytes[k] = (uchar)(u[1] * k); \
    for (uint k = 0; k < 24; ++k) shorts[k] = (ushort)(u[2] + k * 999); \
    stack[0] = u[0] * 77777 + 12345 * u[3] + (uint)limit[1]; \
    for (uint k = 0; top > 0 && k < 60; ++k) { \
        const uint v = stack[--top]; r = r * 5 + v; \
        if (top < 30 && (v & 3) != 0) { stack[top++] = v >> 1; stack[top++] = v >> 2 ^ k; } \
    } \
    for (uint k = 0; k < 9; ++k) { bytes[(r >> k) % 40] += (uchar)(r >> k); shorts[(r >> k) % 24] ^= (ushort)(r * k); } \
    for (uint k = 0; k < 4; ++k) s = s * 3 + deep(r >> k, u[2] + k) + bytes[(s + k) % 40] + shorts[(r + k) % 24];

// These walk through x and w. n turns or less, g is the thread. x starts at any multiple of four bytes.
#define WALK \
    s = g; for (uint k = 0; k < n; k++) { s = s * 3 + x[g * stride + k] * w[k + from]; t = k ^ s; }
#define WALK_UNEVEN \
    t = 7; \
    if (g > 900) { s = 1; t = 2; } \
    else for (uint k = from; k < (g * 7) % 13; k++) { t = s; s = s * 5 + x[g + k] + w[k * 2 + 1]; }
#define WALK_NESTED \
    for (uint j = 0; j < n; j++) { \
        uint r = j; \
        for (uint k = 0; k < 32; k++) r = r * 3 + x[g + k] * w[j * 4 + k]; \
        for (uint k = 0; k < 7; k++) r ^= x[g + k + j] << k; \
        s += r; \
    } \
    t = ~s;
#define WALK_STORES \
    for (uint k = 0; k < n; k++) { s += x[g * 32 + k] * w[k]; x[g * 32 + k + 1] = s; } \
    t = x[g * 32 + n];
#define WALK_WINDOW \
    const int m = n / 2; \
    for (int j = -m; j <= m; j++) \
        for (int i = -m; i <= m; i++) { \
            s = s * 3 + x[(int)g + 300 + j * (int)stride + i] * w[(j + m) * (2 * m + 1) + i + m]; \
            t = max(t, (uint)i * s); \
        }
#define WALK_FIXED \
    for (uint k = 0; k < 9; k++) s = s * 3 + x[g * 9 + k]; \
    for (uint k = 0; k < 8; k++) s = s * 5 + x[k + 7]; \
    for (uint k = 0; k < 40; k++) t = t * 3 + x[g * 4 + k];

// Filters whose loops run from a thread's position - radius to + radius, over the edges of a picture 40 wide
#define WALK_COLUMN \
    const int gx = g % 40, gy = g / 40; int i = 0; \
    for (int y = gy - (int)n; y <= gy + (int)n; y++) s = s * 3 + x[clamp(y, 0, 24) * 40 + gx] * w[i++]; \
    t = i;
#define WALK_ROW \
    const int gx = g % 40, gy = g / 40; int i = 0; \
    for (int y = gx - (int)n; y <= gx + (int)n; y++) s = s * 3 + x[gy * 40 + clamp(y, 0, 39)] * w[i++]; \
    for (int y = gx; y < gx + (int)(w[n] & 15); y++) t = t * 5 + x[y];
#define WALK_BYTES \
    const int gx = g % 40, gy = g / 40, r = n / 2; \
    BYTES bytes = (BYTES)x; \
    if (gx >= r && gx < 40 - r && gy >= r && gy < 25 - r) { \
        int sum = 0; \
        for (int y = gy - r; y <= gy + r; y++) for (int i = gx - r; i <= gx + r; i++) sum += bytes[y * 40 + i]; \
        s = sum / ((2 * r + 1) * (2 * r + 1)); \
    } else s = bytes[gy * 40 + gx];
// Without a sign: for the first threads g - n is large, and the loop isn't entered. Then a loop with two exits.
#define WALK_WRAP \
    for (uint y = g - n; y <= g + n; y++) s = s * 3 + x[y]; \
    for (uint y = g; y < g + n; y++) { t = t * 3 + x[y]; if ((t & 7) == from) break; }

// Steps of 1 to 196 from each thread's own start to its own end, 0 to 9 turns. The end may come first.
#define WALK_STRIDED \
    const uint by = (n * 12 - 11 + from) & 255, first = g % (by * 2 + 1), end = g * 37 % (by * 9 + 1); \
    for (uint k = first; k < end; k += by) s = s * 3 + x[k]; \
    { uint k = first; do { t = t * 5 + x[k] * x[k + 9]; k += by; } while (k < end); }
// The same for all but one element, as in a simulation of particles
#define WALK_OTHERS \
    const uint by = (n * 12 - 11 + from) & 255, end = by * (g % 10) + n, self = g % (by * 9); \
    const uint me = x[self]; \
    for (uint k = g % by; k < end; k += by) \
        if (k != self) { const uint d = me - x[k]; if ((d & 12) != 0 && d > 99) { s += d; t ^= d * 3; } }
// Threads leave these loops in different turns.
#define WALK_BREAKS \
    for (uint j = 0; j < n; j++) { \
        for (uint k = 0; k < 9; k++) { \
            s = s * 3 + k + j; if ((s & 7) == (g & 7)) break; \
            t ^= s; if ((t & 31) == 5) continue; \
            s += x[g + k]; \
        } \
        if ((s ^ g) % 11 == 3) break; \
        if (g & 1) for (uint k = j; k < n + 2; k++) { \
            t = t * 5 + k; if ((t >> 3 & 7) == (g >> 2 & 7)) break; \
            s ^= x[t & 255]; \
        } \
        for (uint k = 0; k < n; k++) { if (k == (g & 15)) break; for (uint i = 0; i < stride; i++) t = t * 3 + (i ^ s); } \
    }

// The mean of a different number of pixels for each thread, in four sums
#define WALK_BOX \
    const int gx = g % 40, gy = g / 40, h = n; uint p = 0, q = 0, a = 0, b = 0, c = 0; \
    for (int y = clamp(gy - h, 0, 24); y <= clamp(gy + h, 0, 24); y++) \
        for (int i = clamp(gx - h, 0, 39); i <= clamp(gx + h, 0, 39); i++) { \
            const uint v = x[y * 40 + i]; p += v & 255; q += v >> 8 & 255; a += v >> 16 & 255; b += v >> 24; c++; \
        } \
    s = p / c + (q / c << 8); t = a / c + (b / c << 8);

// Loops that read at a clamped position, most threads without need: some take no turn, some start next to INT_MAX or
// anywhere. The position and the values of the last turn are used after the loop.
#define WALK_CLAMPED \
    const int gx = g % 40, low = from * 3, high = 39 - low; int last = -1; uint c = 0; \
    if (g % 3 != 1 || g > 600) \
        for (int y = gx - (int)n; y < gx + (int)(g >> 3 & 7) - 2; y++) { \
            last = clamp(y, low, high); s = s * 3 + x[g / 40 * 40 + last] * w[c]; c += 1; \
        } \
    t = last * 5 + c; \
    int y = g % 5 != 0 ? (int)(g * 2654435769u) : g % 2 != 0 ? 0x7ffffffc : 3; uint v = 0; \
    for (uint k = 0; k < n; k++) { v = x[clamp(y, 3, 30)]; t = t * 3 + v; y = (int)((uint)y + 1u); } \
    s ^= v + (uint)y;

#define TEXT2(...) #__VA_ARGS__
#define TEXT(...) TEXT2(__VA_ARGS__)
static NSString *const kSource =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "static uint deep(uint v, uint n) { " TEXT(DEEP) " }\n"
     "#define BODY(name, ...) kernel void name(device uint2 *out [[buffer(0)]], constant int *limit [[buffer(1)]],\\\n"
     " device const int4 *ints [[buffer(2)]], device const float4 *floats [[buffer(3)]],\\\n"
     " uint at [[thread_position_in_grid]]) {\\\n"
     " const int4 i = ints[at]; const uint4 u = uint4(i); const float4 f = floats[at]; uint r = 0, s = 0;\\\n"
     " __VA_ARGS__ out[at] = uint2(r, s); }\n"
     "BODY(comparisons, " TEXT(COMPARISONS) ")\nBODY(loops, " TEXT(LOOPS) ")\nBODY(early_return, " TEXT(EARLY_RETURN) ")\n"
     "BODY(selects, " TEXT(SELECTS) ")\nBODY(arrays, " TEXT(ARRAYS) ")\n"
     "#define BYTES device const uchar *\n"
     "#define WALKS(name, access, ...) kernel void name(device uint *out [[buffer(0)]], constant int *limit [[buffer(1)]],\\\n"
     " access uint *x [[buffer(2)]], device const uint *w [[buffer(3)]], uint g [[thread_position_in_grid]]) {\\\n"
     " const uint n = limit[0], stride = limit[1], from = limit[2]; uint s = 0, t = 0;\\\n"
     " __VA_ARGS__ out[g * 2] = s; out[g * 2 + 1] = t; }\n"
     "WALKS(walk, device const, " TEXT(WALK) ")\nWALKS(walk_uneven, device const, " TEXT(WALK_UNEVEN) ")\n"
     "WALKS(walk_nested, device const, " TEXT(WALK_NESTED) ")\nWALKS(walk_stores, device, " TEXT(WALK_STORES) ")\n"
     "WALKS(walk_window, device const, " TEXT(WALK_WINDOW) ")\nWALKS(walk_fixed, device const, " TEXT(WALK_FIXED) ")\n"
     "WALKS(walk_column, device const, " TEXT(WALK_COLUMN) ")\nWALKS(walk_row, device const, " TEXT(WALK_ROW) ")\n"
     "WALKS(walk_bytes, device const, " TEXT(WALK_BYTES) ")\nWALKS(walk_wrap, device const, " TEXT(WALK_WRAP) ")\n"
     "WALKS(walk_strided, device const, " TEXT(WALK_STRIDED) ")\nWALKS(walk_others, device const, " TEXT(WALK_OTHERS) ")\n"
     "WALKS(walk_breaks, device const, " TEXT(WALK_BREAKS) ")\nWALKS(walk_box, device const, " TEXT(WALK_BOX) ")\n"
     "WALKS(walk_clamped, device const, " TEXT(WALK_CLAMPED) ")\n"
     "kernel void swap_pairs(device uint *out [[buffer(0)]], device const uint *in [[buffer(2)]],"
     " uint g [[thread_position_in_grid]]) {"
     " const uint a = in[g * 2], b = in[g * 2 + 1]; out[g * 2] = b; out[g * 2 + 1] = a; }\n"
     // each sum gets many numbers, most of them 0
     "kernel void totals(device atomic_uint *out [[buffer(0)]], constant uint *n [[buffer(1)]], device const uint *in [[buffer(2)]],"
     " threadgroup atomic_uint *bins [[threadgroup(0)]], uint g [[thread_position_in_grid]], uint i [[thread_index_in_threadgroup]]) {"
     " for (uint k = i; k < 64; k += 16) atomic_store_explicit(bins + k, 0, memory_order_relaxed);"
     " threadgroup_barrier(mem_flags::mem_threadgroup);"
     " atomic_fetch_add_explicit(bins + in[g] % 64, in[g], memory_order_relaxed);"
     " threadgroup_barrier(mem_flags::mem_threadgroup);"
     " for (uint k = i; k < 64; k += 16)"
     "  atomic_fetch_add_explicit(out + k, atomic_load_explicit(bins + k, memory_order_relaxed), memory_order_relaxed);"
     " atomic_fetch_or_explicit(out + 64 + g % n[0], in[g], memory_order_relaxed);"
     " atomic_fetch_xor_explicit(out + 128 + g % n[0], in[g], memory_order_relaxed);"
     " atomic_fetch_max_explicit(out + 192 + g % n[0], in[g], memory_order_relaxed);"
     " atomic_fetch_min_explicit(out + 256 + g % n[0], in[g], memory_order_relaxed);"
     " atomic_fetch_and_explicit(out + 320 + g % n[0], in[g] | 0xff0, memory_order_relaxed);"
     " const uint before = atomic_fetch_add_explicit(out + 384, in[g], memory_order_relaxed);"   // its result is used
     " atomic_fetch_max_explicit(out + 385, before, memory_order_relaxed); }\n"
     // adds 1 to the thread's own word, and more if its positions don't agree
     "kernel void grid(device atomic_uint *out [[buffer(0)]], constant uint3 *sizes [[buffer(1)]],"
     " uint3 at [[thread_position_in_grid]], uint3 group [[threadgroup_position_in_grid]],"
     " uint3 inside [[thread_position_in_threadgroup]]) {"
     " const uint3 n = sizes[0], size = sizes[1];"
     " const uint v = 1 + (any(at != group * size + inside) ? 1000 : 0) + (any(at >= n) ? 100000 : 0);"
     " atomic_fetch_add_explicit(out + (at.z * n.y + at.y) * n.x + at.x, v, memory_order_relaxed); }\n";

static id<MTLCommandQueue> gQueue;
static id<MTLLibrary> gLibrary;
static NSMutableDictionary<NSString *, id<MTLComputePipelineState>> *gPipelines;
static int gCases;

// offset: where the kernel's result and its first input start in their buffers
static bool dispatch_at(NSString *name, NSArray<id<MTLBuffer>> *buffers, const NSUInteger offset[2], const void *bytes,
                        MTLSize grid, MTLSize group) {
    NSError *error = nil;
    id<MTLComputePipelineState> pipeline = gPipelines[name];
    if (!pipeline)
        gPipelines[name] = pipeline =
            [gQueue.device newComputePipelineStateWithFunction:[gLibrary newFunctionWithName:name] error:&error];
    gCases++;
    id<MTLCommandBuffer> commands = [gQueue commandBuffer];
    if (pipeline) {
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:pipeline];
        [encoder setBytes:bytes length:32 atIndex:1];
        for (NSUInteger i = 0; i < buffers.count; i++)
            [encoder setBuffer:buffers[i] offset:i < 2 ? offset[i] : 0 atIndex:i ? i + 1 : 0];
        [encoder setThreadgroupMemoryLength:256 atIndex:0];
        [encoder dispatchThreads:grid threadsPerThreadgroup:group];
        [encoder endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        error = commands.error;
    }
    if (error)
        printf("%s: %s\n", name.UTF8String, error.description.UTF8String);
    return !error;
}

static bool dispatch(NSString *name, NSArray<id<MTLBuffer>> *buffers, const void *bytes, MTLSize grid, MTLSize group) {
    return dispatch_at(name, buffers, (const NSUInteger[2]){0, 0}, bytes, grid, group);
}

static int grids(void) {
    static const uint kGrids[][3] = {{1, 1, 1}, {17, 5, 1}, {64, 64, 1}, {100, 100, 1}, {129, 65, 1}, {1000, 777, 1},
                                     {257, 3, 9}, {4097, 1, 1}, {65, 65, 65}, {1, 5000, 1}, {300, 1, 40}};
    static const uint kGroups[][3] = {{16, 16, 1}, {8, 8, 1}, {64, 4, 1}, {32, 1, 1}, {1, 1, 1}, {5, 7, 3}, {256, 1, 1}, {4, 4, 4}};
    int failed = 0;
    for (unsigned t = 0; t < sizeof(kGrids) / sizeof(kGrids[0]) * 8; t++)
        @autoreleasepool {
            const uint *g = kGrids[t / 8], *s = kGroups[t % 8], sizes[8] = {g[0], g[1], g[2], 0, s[0], s[1], s[2], 0};
            const size_t n = (size_t)g[0] * g[1] * g[2];
            id<MTLBuffer> out = [gQueue.device newBufferWithLength:(n + GUARD) * 4 options:0];
            size_t wrong = !dispatch(@"grid", @[ out ], sizes, MTLSizeMake(g[0], g[1], g[2]), MTLSizeMake(s[0], s[1], s[2]));
            for (size_t i = 0; i < n + GUARD; i++)
                wrong += ((const uint *)out.contents)[i] != (i < n);
            if (wrong)
                printf("FAIL grid %ux%ux%u in groups of %ux%ux%u: %zu wrong\n", g[0], g[1], g[2], s[0], s[1], s[2], wrong);
            failed += wrong != 0;
        }
    return failed;
}

typedef uint8_t uchar;
static uint deep(uint v, uint n) { DEEP }

static void on_cpu(int body, const int *i, const float *f, const int *limit, uint *out) {
    const uint u[4] = {i[0], i[1], i[2], i[3]};
    uint r = 0, s = 0;
    if (body == 0) {
        COMPARISONS
    } else if (body == 1) {
        LOOPS
    } else if (body == 2) {
        EARLY_RETURN
    } else if (body == 3) {
        SELECTS
    } else {
        ARRAYS
    }
    out[0] = r, out[1] = s;
}

static int bodies(void) {
    static NSString *const kNames[] = {@"comparisons", @"loops", @"early_return", @"selects", @"arrays"};
    static const int kLimits[][8] = {{1, 2, 7, 3, 9, 5, 1, 2}, {0}, {2, 1, 1, 0, 1, 1, 2, 2}, {3, 3, 12, 20, 16, 8, 2, 1},
                                     {0, 4, 5, 4, 3, 2, 1, 1}, {1, 0, 2, 1, 40, 3, 0, 2}};
    id<MTLBuffer> ints = [gQueue.device newBufferWithLength:THREADS * 16 options:0];
    id<MTLBuffer> floats = [gQueue.device newBufferWithLength:THREADS * 16 options:0];
    int *i = ints.contents, failed = 0;
    float *f = floats.contents;
    for (int n = 0; n < THREADS * 4; n++) {               // small numbers, so that many are equal, and the special ones
        i[n] = rand() % 50 ? rand() % 5 - 2 : rand() % 2 ? INT32_MAX : INT32_MIN;
        f[n] = rand() % 40 ? rand() % 5 - 2 : rand() % 2 ? NAN : -0.f;
    }
    for (int t = 0; t < 30; t++)
        @autoreleasepool {
            const int *limit = kLimits[t / 5];
            id<MTLBuffer> out = [gQueue.device newBufferWithLength:THREADS * 8 options:0];
            int wrong = !dispatch(kNames[t % 5], @[ out, ints, floats ], limit,
                                  MTLSizeMake(THREADS, 1, 1), MTLSizeMake(64, 1, 1));
            for (int n = 0; n < THREADS; n++) {
                uint want[2];
                on_cpu(t % 5, i + 4 * n, f + 4 * n, limit, want);
                wrong += memcmp(want, (const uint *)out.contents + 2 * n, sizeof(want)) != 0;
            }
            if (wrong)
                printf("FAIL %s %d: %d of %d wrong\n", kNames[t % 5].UTF8String, t / 5, wrong, THREADS);
            failed += wrong != 0;
        }
    return failed;
}

static uint max(uint a, uint b) { return a > b ? a : b; }
static int clamp(int v, int low, int high) { return v < low ? low : v > high ? high : v; }
typedef const uint8_t *BYTES;

static void walk_on_cpu(int body, uint *x, const uint *w, const int *limit, uint g, uint *out) {
    const uint n = limit[0], stride = limit[1], from = limit[2];
    uint s = 0, t = 0;
    switch (body) {
    case 0: { WALK break; }
    case 1: { WALK_UNEVEN break; }
    case 2: { WALK_NESTED break; }
    case 3: { WALK_STORES break; }
    case 4: { WALK_WINDOW break; }
    case 5: { WALK_FIXED break; }
    case 6: { WALK_COLUMN break; }
    case 7: { WALK_ROW break; }
    case 8: { WALK_BYTES break; }
    case 9: { WALK_WRAP break; }
    case 10: { WALK_STRIDED break; }
    case 11: { WALK_OTHERS break; }
    case 12: { WALK_BREAKS break; }
    case 13: { WALK_BOX break; }
    default: { WALK_CLAMPED break; }
    }
    out[0] = s, out[1] = t;
}

static int walks(void) {
    static NSString *const kNames[] = {@"walk", @"walk_uneven", @"walk_nested", @"walk_stores", @"walk_window", @"walk_fixed",
                                      @"walk_column", @"walk_row", @"walk_bytes", @"walk_wrap",
                                      @"walk_strided", @"walk_others", @"walk_breaks",
                                      @"walk_box", @"walk_clamped"};
    enum { COUNT = 1000, VALUES = 40000 };
    id<MTLBuffer> w = [gQueue.device newBufferWithLength:4096 options:0];
    uint *weights = w.contents, *copy = malloc(VALUES * 4);
    for (uint i = 0; i < 1024; i++)
        weights[i] = (i * 40503u) ^ 5;
    int failed = 0;
    for (int body = 0; body < 15; body++)
        for (int n = 1; n <= (body == 5 ? 2 : 17); n++)
            for (int v = 0; v < 4; v++)
                @autoreleasepool {
                    const int limit[8] = {n, (const int[]){1, 4, 7, 32}[v], body == 1 ? n % 3 : v};
                    const NSUInteger offset[2] = {n % 2 * 4, v * 4};
                    id<MTLBuffer> x = [gQueue.device newBufferWithLength:VALUES * 4 options:0];
                    id<MTLBuffer> out = [gQueue.device newBufferWithLength:COUNT * 8 + 4 options:0];
                    uint *values = x.contents;
                    for (uint i = 0; i < VALUES; i++)
                        values[i] = copy[i] = i * 2654435761u >> 3;
                    int wrong = !dispatch_at(kNames[body], @[ out, x, w ], offset, limit, MTLSizeMake(COUNT, 1, 1),
                                             MTLSizeMake(64, 1, 1));
                    for (uint g = 0; g < COUNT; g++) {
                        uint want[2];
                        walk_on_cpu(body, copy + v, weights, limit, g, want);
                        wrong += memcmp(want, (const uint *)out.contents + n % 2 + 2 * g, sizeof(want)) != 0;
                    }
                    if (wrong)
                        printf("FAIL %s, %d turns, start %d: %d of %d wrong\n", kNames[body].UTF8String, n, v, wrong, COUNT);
                    failed += wrong != 0;
                }
    free(copy);
    return failed;
}

static int totals(void) {
    int failed = 0;
    for (int n = 1; n <= 64; n *= 4)
        @autoreleasepool {
            id<MTLBuffer> out = [gQueue.device newBufferWithLength:400 * 4 options:0];
            id<MTLBuffer> in = [gQueue.device newBufferWithLength:4096 * 4 options:0];
            uint *value = in.contents, want[400] = {0};
            memset((uint *)out.contents + 256, 0xff, 128 * 4);
            memset(want + 256, 0xff, 128 * 4);
            for (uint g = 0; g < 4096; g++) {
                const uint v = value[g] = rand() % 8 ? 0 : rand() & 0xffff, k = g % n;
                want[v % 64] += v;
                want[64 + k] |= v;
                want[128 + k] ^= v;
                want[192 + k] = max(want[192 + k], v);
                want[256 + k] = v < want[256 + k] ? v : want[256 + k];
                want[320 + k] &= v | 0xff0;
                want[384] += v;
            }
            bool right = dispatch(@"totals", @[ out, in ], (const int[8]){n}, MTLSizeMake(4096, 1, 1), MTLSizeMake(16, 1, 1));
            const uint *got = out.contents, largest = got[385];
            right = right && !memcmp(got, want, 385 * 4) && largest <= want[384] && largest > want[384] / 2;
            if (!right)
                printf("FAIL totals of %d\n", n);
            failed += !right;
        }
    return failed;
}

static int in_place(void) {
    id<MTLBuffer> both = [gQueue.device newBufferWithLength:THREADS * 8 options:0];
    uint *value = both.contents;
    for (uint i = 0; i < THREADS * 2; i++)
        value[i] = i;
    int wrong = !dispatch(@"swap_pairs", @[ both, both ], (const int[8]){0}, MTLSizeMake(THREADS, 1, 1), MTLSizeMake(64, 1, 1));
    for (uint i = 0; i < THREADS * 2; i++)
        wrong += value[i] != (i ^ 1);
    if (wrong)
        printf("FAIL swap_pairs: %d wrong\n", wrong);
    return wrong != 0;
}

int main(void) {
    @autoreleasepool {
        NSError *error = nil;
        gQueue = [MTLCreateSystemDefaultDevice() newCommandQueue];
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.mathMode = MTLMathModeSafe;               // comparisons with NaN as in C
        gLibrary = [gQueue.device newLibraryWithSource:kSource options:options error:&error];
        if (!gLibrary) {
            printf("%s\n", error.description.UTF8String);
            return 1;
        }
        gPipelines = [NSMutableDictionary dictionary];
        const int failed = grids() + bodies() + walks() + totals() + in_place();
        printf("%s: %d of %d cases wrong\n", failed ? "FAIL" : "PASS", failed, gCases);
        return failed != 0;
    }
}
