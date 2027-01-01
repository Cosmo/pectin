#include <metal_stdlib>
using namespace metal;
// MetalPerformanceShaders' matrix product (MatrixMultiplyNN and f16MatrixMultiplyNN: dense layers and
// 1 x 1 convolutions of MPSGraph and Core ML), D = alpha * B * A + beta * C, in the shape V3D runs well.
// A thread makes ROWS rows of four columns of D. For each row of A it reads four neighbours and the ROWS elements of B
// they are all multiplied with: 12 numbers for 32 products. pectin_matmul_pack puts B in that order first: block of
// ROWS rows, column. Apple's kernel reads 8 for 16, through threadgroup memory.
// mfcs.c (matmul_dispatch) decides when this can stand in for Apple's kernel.
constant uint ROWS = 8;
struct MPSMatrixMulParameters {
    uint columns, rows, sum;                        // of D; rows of A = columns of B
    uint strideA, strideB, strideC, strideD;        // bytes per row
    float alpha, beta;
};

// Four elements of a row at once. Halves have to start at a multiple of 8 bytes: matmul_dispatch checks it.
static float4 read4(device const float *p) { return float4(*(device const packed_float4 *)p); }
static float4 read4(device const half *p) { return float4(*(device const half4 *)p); }
// rows that matmul_pad reads can start at any element
static float4 read4_anywhere(device const float *p) { return read4(p); }
static float4 read4_anywhere(device const half *p) { return float4(*(device const packed_half4 *)p); }
static void write4(device float *p, float4 v) { *(device packed_float4 *)p = packed_float4(v); }
static void write4(device half *p, float4 v) { *(device half4 *)p = half4(v); }

// The same in D and C, whose last columns can be fewer than four
template <typename T>
static float4 read(device const T *c, constant MPSMatrixMulParameters &p, uint stride, uint row, uint column) {
    device const T *from = c + row * (stride / sizeof(T)) + column;
    if (column + 4 <= p.columns) return read4(from);
    float4 v = float4(from[0], 0, 0, 0);
    if (column + 1 < p.columns) v[1] = from[1];
    if (column + 2 < p.columns) v[2] = from[2];
    return v;
}
template <typename T>
static void write(device T *d, constant MPSMatrixMulParameters &p, uint row, uint column, float4 v) {
    device T *to = d + row * (p.strideD / sizeof(T)) + column;
    if (column + 4 <= p.columns) return write4(to, v);
    to[0] = T(v[0]);
    if (column + 1 < p.columns) to[1] = T(v[1]);
    if (column + 2 < p.columns) to[2] = T(v[2]);
}

// x: four columns of B per thread, y: block of rows
template <typename T>
kernel void matmul_pack(device const T *b [[buffer(1)]], constant MPSMatrixMulParameters &p [[buffer(4)]],
                        device float4 *packed [[buffer(5)]], uint2 at [[thread_position_in_grid]]) {
    if (at.x >= p.sum * 2) return;
    const uint column = at.x / 2, first = at.y * ROWS + (at.x & 1) * 4;
    float4 v = 0;
    for (uint i = 0; i < 4; ++i) if (first + i < p.rows) v[i] = b[(first + i) * (p.strideB / sizeof(T)) + column];
    packed[at.y * p.sum * (ROWS / 4) + at.x] = v;
}

// Rows of A, filled up to a multiple of four columns
template <typename T>
kernel void matmul_pad(device const T *a [[buffer(0)]], constant MPSMatrixMulParameters &p [[buffer(4)]],
                       device float4 *padded [[buffer(5)]], uint2 at [[thread_position_in_grid]]) {
    if (at.x * 4 >= p.columns || at.y >= p.sum) return;
    device const T *from = a + at.y * (p.strideA / sizeof(T)) + at.x * 4;
    float4 v = 0;
    if (at.x * 4 + 4 <= p.columns) v = read4_anywhere(from);
    else for (uint i = 0; at.x * 4 + i < p.columns; ++i) v[i] = from[i];
    padded[at.y * ((p.columns + 3) / 4) + at.x] = v;
}

constant uint ACROSS = 65535;   // groups across, the most there can be
// threads, in groups of 16: four columns of up to 64 of D, then blocks of rows, then the next 64 columns. So the part
// of A that is in use at a time is small enough for the cache.
template <typename A, typename T>
kernel void matmul(device const A *a [[buffer(0)]], device const T *c [[buffer(2)]], device T *d [[buffer(3)]],
                   constant MPSMatrixMulParameters &p [[buffer(4)]], device const float4 *packed [[buffer(5)]],
                   uint2 group_ [[threadgroup_position_in_grid]], uint lane [[thread_index_in_threadgroup]]) {
    const uint2 group = simd_broadcast_first(group_);
    const uint fours = (p.columns + 3) / 4, across = min(fours, 16u), blocks = (p.rows + ROWS - 1) / ROWS;
    const uint threads_ = (fours + across - 1) / across * across * blocks;
    const uint first = (group.y * ACROSS + group.x) * 16;
    if (first >= threads_) return;
    const uint at = min(first + lane, threads_ - 1), places = at / across, strip = places / blocks, block = places - strip * blocks;
    const uint want = strip * across + at - places * across, column = min(want, fours - 1) * 4, step = p.strideA / sizeof(A);
    device const A *from = a + column;
    device const float4 *b = packed + block * p.sum * (ROWS / 4);
    float4 s[ROWS];
    for (uint r = 0; r < ROWS; ++r) s[r] = 0;
    for (uint k = 0; k < p.sum; ++k, from += step, b += ROWS / 4) {
        const float4 v = read4(from), w0 = b[0], w1 = b[1];
        s[0] += v * w0[0]; s[1] += v * w0[1]; s[2] += v * w0[2]; s[3] += v * w0[3];
        s[4] += v * w1[0]; s[5] += v * w1[1]; s[6] += v * w1[2]; s[7] += v * w1[3];
    }
    if (first + lane >= threads_ || want >= fours) return;
    if (p.beta != 0) {
#define ADD(r) if (block * ROWS + r < p.rows) s[r] = s[r] * p.alpha + read(c, p, p.strideC, block * ROWS + r, column) * p.beta;
        ADD(0) ADD(1) ADD(2) ADD(3) ADD(4) ADD(5) ADD(6) ADD(7)
    } else if (p.alpha != 1) {
        for (uint r = 0; r < ROWS; ++r) s[r] *= p.alpha;
    }
#define WRITE(r) if (block * ROWS + r < p.rows) write(d, p, block * ROWS + r, column, s[r]);
    WRITE(0) WRITE(1) WRITE(2) WRITE(3) WRITE(4) WRITE(5) WRITE(6) WRITE(7)
}

#define KERNELS(name, T)                                                                                               \
    template [[host_name("pectin_matmul_pack" name)]] kernel void matmul_pack<T>(device const T *, constant MPSMatrixMulParameters &, \
                                                                                 device float4 *, uint2);              \
    template [[host_name("pectin_matmul_pad" name)]] kernel void matmul_pad<T>(device const T *, constant MPSMatrixMulParameters &, \
                                                                               device float4 *, uint2);                \
    template [[host_name("pectin_matmul" name)]] kernel void matmul<T, T>(device const T *, device const T *, device T *, \
                                                                          constant MPSMatrixMulParameters &, device const float4 *, uint2, uint);
KERNELS("", float)
KERNELS("_half", half)
template [[host_name("pectin_matmul_padded_half")]] kernel void matmul<float, half>(device const float *, device const half *, device half *,
                                                                          constant MPSMatrixMulParameters &, device const float4 *, uint2, uint);
