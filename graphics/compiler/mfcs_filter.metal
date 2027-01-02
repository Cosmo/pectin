#include <metal_stdlib>
using namespace metal;
// MetalPerformanceShaders' separable filters with many weights (kNx1RGBA6X1Yf and k1xNRGBA1X6Yf: Gaussian blurs
// and other convolutions wider than nine pixels), in the shape V3D runs well. Like in Apple's kernels a thread
// makes OUT pixels along the filter. Apple's keep 13 pixels and eight weights in registers, more than V3D has, so
// most of them went through memory. Here one weight after the other is applied to all OUT pixels: that takes the
// OUT source pixels below the filter, and the next weight needs only one new one, which takes the oldest's place.
// The arguments are those of Apple's kernels (mfcs.c, filter_create).
constant int OUT = 6;
struct MPSFilterParams {
    short2 source;                  // offset of the source
    ushort2 destination, end;       // first pixel of the destination, and the end of it
    float bias;
    half biasHalf;
    ushort weights;
};

template <bool down>
static void run(texture2d<float> from, texture2d<float, access::write> to, constant MPSFilterParams &p,
                   constant float *weight, sampler edge, uint2 block) {
    const uint2 along = down ? uint2(0, 1) : uint2(1, 0);
    const uint2 first = block * (along * (OUT - 1) + 1), out = first + uint2(p.destination);
    if (any(out >= uint2(p.end))) return;
    const float2 step = float2(along);
    const int count = p.weights;
    float2 at = float2(int2(first) + int2(p.source) - int2(along) * (count / 2));
    float4 t[OUT], sum[OUT];
    for (int i = 0; i < OUT; ++i) {
        t[i] = from.sample(edge, at);
        at += step;
        sum[i] = p.bias;
    }
    for (int i = 0;;) {
        float w;
#define WEIGHT(n)                                                                                                  \
        w = weight[i];                                                                                             \
        sum[0] += w * t[n];                                                                                        \
        sum[1] += w * t[(n + 1) % OUT];                                                                            \
        sum[2] += w * t[(n + 2) % OUT];                                                                            \
        sum[3] += w * t[(n + 3) % OUT];                                                                            \
        sum[4] += w * t[(n + 4) % OUT];                                                                            \
        sum[5] += w * t[(n + 5) % OUT];                                                                            \
        if (++i >= count) break;                                                                                   \
        t[n] = from.sample(edge, at);                                                                              \
        at += step;
        WEIGHT(0) WEIGHT(1) WEIGHT(2) WEIGHT(3) WEIGHT(4) WEIGHT(5)
    }
    for (int i = 0; i < OUT; ++i) {
        const uint2 pixel = out + along * i;
        if (all(pixel < uint2(p.end))) to.write(sum[i], pixel);
    }
}

kernel void pectin_filter_across(texture2d<float> from [[texture(0)]], texture2d<float, access::write> to [[texture(1)]],
                                 constant MPSFilterParams &p [[buffer(0)]], constant float *weight [[buffer(1)]],
                                 sampler edge [[sampler(0)]], ushort2 block [[thread_position_in_grid]]) {
    run<false>(from, to, p, weight, edge, uint2(block));
}
kernel void pectin_filter_down(texture2d<float> from [[texture(0)]], texture2d<float, access::write> to [[texture(1)]],
                               constant MPSFilterParams &p [[buffer(0)]], constant float *weight [[buffer(1)]],
                               sampler edge [[sampler(0)]], ushort2 block [[thread_position_in_grid]]) {
    run<true>(from, to, p, weight, edge, uint2(block));
}
