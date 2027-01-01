#include <metal_stdlib>
using namespace metal;
// MetalPerformanceShaders' 2D convolution (ndArrayConvolution2D: MPSGraph, Core ML) in the shape V3D
// runs well. Apple's kernel shares pixels and weights through threadgroup memory, which is ordinary
// memory behind the TMU on V3D, and waits at two barriers per four input channels: about 5 GMAC/s.
// Here a thread makes four output channels of PIXELS neighbours in a row, and for each input channel reads the
// four weights and the PIXELS values they all meet: 12 numbers for 32 products. Two kernels put both in
// that order first: pectin_conv2d_weights (64 output channels, kernel position, input channel, output channel), and
// pectin_conv2d_source (row, input channel, x, with zeros around the image). With a step of n there are n such rows,
// each with every nth pixel, so that the neighbours stay neighbours. Nothing is kept between dispatches.
//
// Apple's own linked functions still read the source and weights and write the result, so data types
// and operations MPSGraph has fused into them stay as they are. mfcs.c (conv2d_dispatch) decides when
// this can stand in. AIR: tests/graphics/mfcs/mip_air_gen.m -> mfcs_conv2d_air.h.
constant uint PIXELS = 8;
constant uint ACROSS = 65535;   // groups across, the most there can be
// Fixed for each variant: mfcs.c puts the values into the code.
struct Variant {
    uint buffers;       // Apple's device buffers: source, weights, ..., result
    uint read4;         // four input channels can be read at once
    uint write4;        // four output channels can be written at once
    uint axis;          // the images' dimension that holds the channels: 0, or 2: x, y, channel
};
struct Layout {
    uint2 source, destination;  // pixels; an image of 1 x 1 taps is one long row
    int2 first;                 // the source row and column (in steps) the packed source starts with
    uint width, rows;           // of the packed source
    uint fours, across;         // threads for the output channels, and along a row
    uint places, threads;       // blocks of PIXELS pixels, and threads, for an image
    uint taps, channels;        // kernel positions, input channels
    uint block;                 // threads that find their weights side by side: a group's, or all
    uint down, image;           // from a row of the result to the next, and from an image, in the packed source
};

struct MPSNDArrayKernelParameters { uint4 offset, sizes, strides; ulong4 strides64; };
struct MPSNDArrayConvolution2DParams {
    uint4 divide[8];        // (by values below; not needed here)
    uint inputChannels, outputChannels, kernelWidth, kernelHeight, groups, batchSize;
    uint2 source, destination, gradient;
    int2 offsets;
    uint2 strides, dilations;
};
struct _MPSKernelInOut {
    array_ref<device void *> buffers;
    array_ref<texture2d<float>> textures;
    array_ref<texture2d_array<float>> arrays;
    texture2d<float> texture;
};
typedef thread const _MPSKernelInOut &InOut;
typedef constant MPSNDArrayKernelParameters *Arrays;
// position: channel, x, y, image (or as Variant.axis says) / output channel, input channel, kernel x, kernel y
[[visible]] float prefixPrimary_f(InOut io, Arrays arrays, uint4 position, uint buffers);
[[visible]] float4 prefixPrimary_4xf(InOut io, Arrays arrays, uint4 position, uint buffers);
[[visible]] float prefixSecondary_f(InOut io, Arrays arrays, uint4 position, uint buffers);
[[visible]] void postfixPrimary_f(InOut io, Arrays arrays, uint4 position, uint buffers, float value);
[[visible]] void postfixPrimary_4xf(InOut io, Arrays arrays, uint4 position, uint buffers, float4 value);

static uint4 order(constant Variant &is, uint4 at) { return is.axis == 0 ? at : at.yzxw; }

// threads, in groups of 16: Layout.block times four output channels, then input channels, kernel positions and blocks
kernel void pectin_conv2d_weights(device void *b0 [[buffer(0)]], device void *b1 [[buffer(1)]],
                                  constant Variant &is [[buffer(21)]], constant Layout &l [[buffer(20)]],
                                  device float4 *packed [[buffer(22)]], Arrays arrays [[buffer(23)]],
                                  constant MPSNDArrayConvolution2DParams &c [[buffer(29)]],
                                  uint3 group [[threadgroup_position_in_grid]],
                                  uint lane [[thread_index_in_threadgroup]]) {
    const array<device void *, 2> buffers = { b0, b1 };
    _MPSKernelInOut io;
    io.buffers = buffers;
    const uint at = (group.y * ACROSS + group.x) * 16 + lane, rows = at / l.block, rest = rows / c.inputChannels;
    const uint in = rows - rest * c.inputChannels, block = rest / l.taps, tap = rest - block * l.taps, ky = tap / c.kernelWidth;
    const uint out = (block * l.block + at - rows * l.block) * 4;
    if (out >= (l.fours + l.block) * 4) return;
    float4 w = 0;
    for (uint i = 0; i < 4; ++i)
        if (out + i < c.outputChannels)
            w[i] = prefixSecondary_f(io, arrays, uint4(out + i, in, tap - ky * c.kernelWidth, ky), is.buffers);
    packed[at] = w;
}

static float4 source4(constant Variant &is, InOut io, Arrays arrays, uint4 at, uint channels) {
    if (is.read4) return prefixPrimary_4xf(io, arrays, at, is.buffers);
    float4 v = 0;
    for (uint i = 0; i < 4; ++i)
        if (at.x + i < channels) v[i] = prefixPrimary_f(io, arrays, order(is, at + uint4(i, 0, 0, 0)), is.buffers);
    return v;
}

// x: 16 times four pixels of four input channels, y: row, z: image
kernel void pectin_conv2d_source(device void *b0 [[buffer(0)]], device void *b1 [[buffer(1)]], device void *b2 [[buffer(2)]],
                                 device void *b3 [[buffer(3)]], device void *b4 [[buffer(4)]], device void *b5 [[buffer(5)]],
                                 device void *b6 [[buffer(6)]], device void *b7 [[buffer(7)]],
                                 constant Variant &is [[buffer(21)]], constant Layout &l [[buffer(20)]],
                                 device float4 *packed [[buffer(22)]], Arrays arrays [[buffer(23)]],
                                 constant MPSNDArrayConvolution2DParams &c [[buffer(29)]],
                                 uint3 group_ [[threadgroup_position_in_grid]], uint lane [[thread_index_in_threadgroup]]) {
    const uint3 group = simd_broadcast_first(group_);
    const array<device void *, 8> buffers = { b0, b1, b2, b3, b4, b5, b6, b7 };
    _MPSKernelInOut io;
    io.buffers = buffers;
    const uint fours = l.width / 4, at = group.x * 16 + lane, in = at / fours * 4, column = (at % fours) * 4;
    if (in >= c.inputChannels) return;
    const uint row = group.y / c.strides.x, phase = group.y - row * c.strides.x;
    const int y = int(row) + l.first.y, x = (int(column) + l.first.x) * int(c.strides.x) + int(phase);
    float4 v[4];
    for (uint i = 0; i < 4; ++i) {
        const int2 p = int2(x + int(i * c.strides.x), y);
        v[i] = 0;
        if (all(p >= 0) && all(p < int2(l.source))) {
            uint2 from = uint2(p);
            if (l.source.x != c.source.x) from = uint2(from.x % c.source.x, from.x / c.source.x);
            v[i] = source4(is, io, arrays, uint4(in, from, group.z), c.inputChannels);
        }
    }
    device float4 *to = packed + ((group.z * l.rows + group.y) * c.inputChannels + in) * fours + column / 4;
    for (uint i = 0; i < 4 && in + i < c.inputChannels; ++i) to[i * fours] = float4(v[0][i], v[1][i], v[2][i], v[3][i]);
}

static void result(constant Variant &is, InOut io, Arrays arrays, uint4 at, uint channels, float4 v) {
    if (is.write4) return postfixPrimary_4xf(io, arrays, at, is.buffers, v);
    postfixPrimary_f(io, arrays, order(is, at), is.buffers, v[0]);
    if (at.x + 1 < channels) postfixPrimary_f(io, arrays, order(is, at + uint4(1, 0, 0, 0)), is.buffers, v[1]);
    if (at.x + 2 < channels) postfixPrimary_f(io, arrays, order(is, at + uint4(2, 0, 0, 0)), is.buffers, v[2]);
    if (at.x + 3 < channels) postfixPrimary_f(io, arrays, order(is, at + uint4(3, 0, 0, 0)), is.buffers, v[3]);
}

// threads: Layout.block times four output channels, then PIXELS pixels, then rows, then blocks; z: image
kernel void pectin_conv2d(device void *b0 [[buffer(0)]], device void *b1 [[buffer(1)]], device void *b2 [[buffer(2)]],
                          device void *b3 [[buffer(3)]], device void *b4 [[buffer(4)]], device void *b5 [[buffer(5)]],
                          device void *b6 [[buffer(6)]], device void *b7 [[buffer(7)]],
                          constant Variant &is [[buffer(21)]], constant Layout &l [[buffer(20)]],
                          device const float4 *weights [[buffer(22)]], Arrays arrays [[buffer(23)]],
                          device const float *source [[buffer(24)]],
                          constant uint *taps [[buffer(25)]],      // where each kernel position starts in the packed source
                          constant MPSNDArrayConvolution2DParams &c [[buffer(29)]],
                          uint3 group_ [[threadgroup_position_in_grid]], uint lane [[thread_index_in_threadgroup]]) {
    const uint3 group = simd_broadcast_first(group_);
    const array<device void *, 8> buffers = { b0, b1, b2, b3, b4, b5, b6, b7 };
    _MPSKernelInOut io;
    io.buffers = buffers;
    if ((group.y * ACROSS + group.x) * 16 >= l.threads) return;
    const uint thread_ = (group.y * ACROSS + group.x) * 16 + lane, at = min(thread_, l.threads - 1);
    // All pixels for 64 output channels before the next 64: then the weights that are in use fit into the cache.
    const uint places = at / l.block, block = places / l.places, place = places - block * l.places;
    const uint out = block * l.block + at - places * l.block;
    uint y = place / l.across;
    const uint x = (place - y * l.across) * PIXELS;
    device const float *first = source + group.z * l.image + y * l.down + x;
    device const float4 *w = weights + (block * l.channels * l.taps - block) * l.block + out;
    float4 s[PIXELS];
    for (uint i = 0; i < PIXELS; ++i) s[i] = 0;
    for (uint tap = 0; tap < l.taps; ++tap) {
        device const float *v = first + taps[tap];
        for (uint in = 0; in < l.channels; ++in, v += l.width, w += l.block) {
            const float4 k = *w, a = float4(*(device const packed_float4 *)v), b = float4(*(device const packed_float4 *)(v + 4));
            s[0] += k * a[0]; s[1] += k * a[1]; s[2] += k * a[2]; s[3] += k * a[3];
            s[4] += k * b[0]; s[5] += k * b[1]; s[6] += k * b[2]; s[7] += k * b[3];
        }
    }
    if (thread_ >= l.threads || out >= l.fours) return;
    uint column = x;
    if (l.destination.x != c.destination.x) { y = x / c.destination.x; column = x - y * c.destination.x; }
#define RESULT(i) { \
        if (x + i < l.destination.x) result(is, io, arrays, uint4(out * 4, column, y, group.z), c.outputChannels, s[i]); \
        if (++column == c.destination.x) { column = 0; ++y; } }
    RESULT(0) RESULT(1) RESULT(2) RESULT(3) RESULT(4) RESULT(5) RESULT(6) RESULT(7)
}
