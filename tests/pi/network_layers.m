// Convolutions, depthwise convolutions and matrix products of MPSGraph, as neural networks use them, in the shapes
// that Pectin's own kernels do (graphics/compiler/mfcs_conv2d.metal, mfcs_depthwise.metal and mfcs_matmul.metal) and
// in some that stay with Apple's. Every result is compared with a plain loop on the CPU. The error allowed is a part
// of the largest value in the result: 2e-3 with 16-bit floats, 1e-5 with 32-bit. This program passes on an Apple GPU.
// MPSGraph fuses pixel shuffles, transpositions and reshapes into the convolution, so its arrays have other shapes then.
// The same for MPSImageConvolution with separable weights wider than nine pixels (mfcs_filter.metal).
// clang -O2 -fobjc-arc -framework Metal -framework MetalPerformanceShaders -framework MetalPerformanceShadersGraph -framework Foundation network_layers.m
#import <Foundation/Foundation.h>
#import <MetalPerformanceShaders/MetalPerformanceShaders.h>
#import <MetalPerformanceShadersGraph/MetalPerformanceShadersGraph.h>
#include <math.h>
#include <stdio.h>

enum kind { CONVOLUTION, DEPTHWISE, PRODUCT };
enum padding { SAME, VALID, UNEVEN };                     // UNEVEN: 2 left, 0 right, 1 above, 3 below
// BIAS: added values and a ReLU, GROUPS: two groups, EACH: a group per channel. SHUFFLED, TURNED and FLAT change the
// order of the result, FROM_TURNED that of the source. SEPARABLE: EACH between two 1 x 1 convolutions, from and to 64.
// ADDED: the same, and the first one adds values, which MPSGraph fuses into the function that reads the source.
enum extra { NOTHING, BIAS, GROUPS, EACH, SHUFFLED, TURNED, FLAT, FROM_TURNED, SEPARABLE, ADDED };

// For a product: width and height of the result, in is the length of the sums, out the number of matrices.
static const struct layer {
    enum kind kind;
    int width, height, in, out, kernel, stride, dilation;
    enum padding padding;
    bool channels_first;
    enum extra extra;
    bool is_float;
} kLayers[] = {
    {CONVOLUTION, 64, 48, 32, 32, 3, 1, 1, SAME, false, NOTHING, false},
    {CONVOLUTION, 64, 48, 3, 24, 3, 2, 1, SAME, false, NOTHING, false},
    {CONVOLUTION, 61, 47, 24, 40, 3, 1, 1, VALID, false, BIAS, false},
    {CONVOLUTION, 64, 48, 16, 16, 5, 1, 1, SAME, false, NOTHING, false},
    {CONVOLUTION, 64, 48, 17, 19, 3, 1, 2, SAME, false, NOTHING, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 1, 1, UNEVEN, false, BIAS, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 1, 1, SAME, true, NOTHING, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 2, 1, SAME, true, BIAS, false},
    {CONVOLUTION, 64, 48, 32, 32, 1, 1, 1, SAME, false, NOTHING, false},
    {CONVOLUTION, 64, 48, 30, 10, 1, 1, 1, SAME, false, BIAS, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 1, 1, SAME, false, GROUPS, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 1, 1, SAME, false, BIAS, true},
    {CONVOLUTION, 3, 3, 32, 32, 3, 1, 1, SAME, false, NOTHING, false},
    {CONVOLUTION, 128, 128, 3, 1, 7, 1, 1, SAME, false, BIAS, false},
    {CONVOLUTION, 64, 48, 32, 32, 3, 3, 2, SAME, false, NOTHING, false},
    {CONVOLUTION, 64, 48, 15, 32, 3, 2, 3, UNEVEN, true, NOTHING, true},
    {CONVOLUTION, 48, 48, 64, 252, 3, 1, 1, SAME, false, NOTHING, true},
    {CONVOLUTION, 20, 24, 30, 301, 3, 1, 1, SAME, true, NOTHING, false},
    {CONVOLUTION, 320, 320, 3, 32, 3, 2, 1, SAME, false, BIAS, true},
    {CONVOLUTION, 48, 48, 64, 256, 3, 1, 1, SAME, false, SHUFFLED, true},
    {CONVOLUTION, 48, 48, 64, 64, 3, 1, 1, SAME, false, SHUFFLED, true},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, true, SHUFFLED, false},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, false, TURNED, true},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, true, TURNED, true},
    {CONVOLUTION, 32, 32, 32, 32, 3, 1, 1, SAME, false, TURNED, true},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, false, FROM_TURNED, true},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, true, FROM_TURNED, false},
    {CONVOLUTION, 32, 32, 32, 32, 3, 1, 1, SAME, true, FROM_TURNED, true},
    {CONVOLUTION, 48, 32, 16, 32, 3, 1, 1, SAME, false, FLAT, false},
    {CONVOLUTION, 32, 32, 32, 32, 1, 1, 1, SAME, true, TURNED, false},
    {CONVOLUTION, 40, 40, 384, 384, 3, 1, 1, SAME, false, EACH, true},
    {CONVOLUTION, 80, 80, 192, 192, 3, 2, 1, SAME, true, EACH, false},
    {CONVOLUTION, 32, 18, 384, 384, 3, 1, 4, SAME, false, EACH, true},
    {CONVOLUTION, 40, 40, 384, 384, 3, 1, 1, SAME, false, SEPARABLE, true},
    {CONVOLUTION, 40, 40, 384, 384, 3, 1, 1, SAME, false, ADDED, true},
    {CONVOLUTION, 41, 23, 68, 68, 3, 2, 1, SAME, false, ADDED, true},
    {CONVOLUTION, 41, 23, 68, 68, 3, 1, 3, SAME, false, ADDED, false},
    {CONVOLUTION, 42, 23, 68, 68, 3, 2, 1, UNEVEN, false, ADDED, true},
    {CONVOLUTION, 43, 23, 66, 66, 3, 1, 1, VALID, false, ADDED, true},
    {CONVOLUTION, 39, 23, 20, 20, 3, 3, 2, SAME, true, ADDED, true},
    {CONVOLUTION, 41, 23, 68, 68, 5, 1, 1, SAME, false, ADDED, true},
    {CONVOLUTION, 32, 18, 192, 192, 3, 1, 2, SAME, false, SEPARABLE, true},
    {CONVOLUTION, 80, 80, 192, 192, 3, 2, 1, SAME, false, SEPARABLE, true},
    {CONVOLUTION, 40, 40, 384, 384, 3, 1, 1, SAME, true, SEPARABLE, true},
    {DEPTHWISE, 64, 48, 32, 32, 3, 1, 1, SAME, false, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 3, 2, 1, SAME, false, NOTHING, false},
    {DEPTHWISE, 61, 47, 30, 30, 3, 1, 1, VALID, false, BIAS, false},
    {DEPTHWISE, 64, 48, 32, 32, 5, 1, 1, SAME, false, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 5, 2, 1, SAME, false, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 3, 1, 2, SAME, false, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 3, 1, 1, SAME, true, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 3, 2, 1, SAME, true, NOTHING, false},
    {DEPTHWISE, 61, 47, 30, 30, 3, 1, 1, VALID, true, BIAS, false},
    {DEPTHWISE, 64, 48, 32, 32, 5, 1, 1, SAME, true, NOTHING, false},
    {DEPTHWISE, 64, 48, 32, 32, 3, 1, 1, SAME, false, NOTHING, true},
    {DEPTHWISE, 64, 48, 32, 32, 3, 1, 1, SAME, true, NOTHING, true},
    {PRODUCT, 64, 64, 64, 1, .is_float = true},
    {PRODUCT, 130, 77, 33, 1, .is_float = true},
    {PRODUCT, 256, 256, 256, 1, .is_float = true},
    {PRODUCT, 5, 5, 7, 1, .is_float = true},
    {PRODUCT, 30, 50, 20, 3, .extra = BIAS, .is_float = true},
    {PRODUCT, 128, 128, 64, 1},
    {PRODUCT, 300, 196, 300, 1, .extra = BIAS},
    {PRODUCT, 33, 50, 21, 1},
    {PRODUCT, 131, 75, 40, 2},
    {PRODUCT, 7, 200, 64, 1},
    {PRODUCT, 1030, 70, 41, 1, .is_float = true},
    {PRODUCT, 960, 576, 160, 1, .is_float = true},
    {PRODUCT, 64, 2304, 128, 1, .is_float = true},
};
static const char *const kKinds[] = {"convolution", "depthwise", "product"};
static const char *const kExtras[] = {"", ", bias", ", 2 groups", ", a group per channel", ", pixel shuffle", ", turned result",
                                      ", flat result", ", turned source", ", between 1 x 1", ", between 1 x 1 with bias"};

static size_t count(NSArray<NSNumber *> *shape) {
    size_t n = 1;
    for (NSNumber *side in shape)
        n *= side.unsignedIntValue;
    return n;
}

static NSData *from_floats(const float *v, size_t n, bool is_float) {
    NSMutableData *d = [NSMutableData dataWithLength:n * (is_float ? 4 : 2)];
    for (size_t i = 0; i < n; i++) {
        if (is_float)
            ((float *)d.mutableBytes)[i] = v[i];
        else
            ((__fp16 *)d.mutableBytes)[i] = v[i];
    }
    return d;
}

// Values from -1 to 1 that a 16-bit float holds exactly
static float *values(size_t n) {
    static unsigned seed = 1;
    float *v = malloc(n * sizeof(*v));
    for (size_t i = 0; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        v[i] = (int)(seed >> 16 & 0x7ff) / 1024.f - 1;
    }
    return v;
}

static bool separable(const struct layer *l) {
    return l->extra == SEPARABLE || l->extra == ADDED;
}

static int groups_of(const struct layer *l) {
    return l->kind == DEPTHWISE || l->extra == EACH || separable(l) ? l->in : l->extra == GROUPS ? 2 : 1;
}

static int result_side(const struct layer *l, int size, int padding) {
    return l->padding == SAME ? (size + l->stride - 1) / l->stride
                              : (size + (l->padding == VALID ? 0 : padding) - (l->kernel - 1) * l->dilation - 1) / l->stride + 1;
}

// A layer's picture with the channels first, or last, in the other order
static float *other_order(const float *v, int width, int height, int channels, bool first) {
    float *to = malloc((size_t)width * height * channels * sizeof(*to));
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            for (int c = 0; c < channels; c++) {
                const size_t a = ((size_t)c * height + y) * width + x, b = ((size_t)y * width + x) * channels + c;
                to[first ? b : a] = v[first ? a : b];
            }
    return to;
}

// The result as SHUFFLED and TURNED order it
static float *in_order(const struct layer *l, const float *v, int width, int height) {
    float *to = malloc((size_t)width * height * l->out * sizeof(*to));
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            for (int c = 0; c < l->out; c++) {
                size_t at;
                if (l->extra == SHUFFLED) {
                    const size_t sy = y * 2 + c % 4 / 2, sx = x * 2 + c % 2, n = l->out / 4;
                    at = l->channels_first ? (c / 4 * (height * 2) + sy) * width * 2 + sx : (sy * width * 2 + sx) * n + c / 4;
                } else {
                    at = l->channels_first ? ((size_t)x * height + y) * l->out + c : ((size_t)c * width + x) * height + y;
                }
                to[at] = v[l->channels_first ? ((size_t)c * height + y) * width + x : ((size_t)y * width + x) * l->out + c];
            }
    return to;
}

static int before(const struct layer *l, int size, int result, bool down) {
    if (l->padding != SAME)
        return l->padding == VALID ? 0 : down ? 1 : 2;
    return MAX((result - 1) * l->stride + (l->kernel - 1) * l->dilation + 1 - size, 0) / 2;
}

static void on_cpu(const struct layer *l, const float *a, const float *b, const float *bias, int width, int height, float *out) {
    if (l->kind == PRODUCT) {
        for (int m = 0; m < l->out; m++)
            for (int y = 0; y < height; y++)
                for (int x = 0; x < width; x++) {
                    double sum = l->extra ? .5 : 0;
                    for (int i = 0; i < l->in; i++)
                        sum += (double)a[(m * height + y) * l->in + i] * b[(m * l->in + i) * width + x];
                    out[(m * height + y) * width + x] = sum;
                }
        return;
    }
    const int groups = groups_of(l), in = l->in / groups, k = l->kernel;
    const int left = before(l, l->width, width, false), top = before(l, l->height, height, true);
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            for (int o = 0; o < l->out; o++) {
                double sum = l->extra == BIAS ? bias[o] : 0;
                for (int t = 0; t < k * k; t++) {
                    const int sx = x * l->stride - left + t % k * l->dilation, sy = y * l->stride - top + t / k * l->dilation;
                    if (sx < 0 || sy < 0 || sx >= l->width || sy >= l->height)
                        continue;
                    for (int i = 0; i < in; i++) {
                        const int c = o / (l->out / groups) * in + i;
                        sum += (double)b[(t * in + i) * l->out + o] *
                               a[l->channels_first ? (c * l->height + sy) * l->width + sx : (sy * l->width + sx) * l->in + c];
                    }
                }
                out[l->channels_first ? (o * height + y) * width + x : (y * width + x) * l->out + o] =
                    l->extra == BIAS ? fmax(sum, 0) : sum;
            }
}

static void clamp6(float *v, size_t n) {
    for (size_t i = 0; i < n; i++)
        v[i] = fminf(fmaxf(v[i], 0), 6);
}

// v: the source, the weights of the three layers and the added values
static void separable_on_cpu(const struct layer *l, float *const v[5], int width, int height, float *out) {
    const struct layer first = {CONVOLUTION, l->width, l->height, 64, l->in, 1, 1, 1, SAME, l->channels_first};
    const struct layer last = {CONVOLUTION, width, height, l->out, 64, 1, 1, 1, SAME, l->channels_first};
    const size_t n = (size_t)l->width * l->height * l->in, m = (size_t)width * height * l->out;
    float *a = malloc(n * 4), *b = malloc(m * 4);
    on_cpu(&first, v[0], v[1], NULL, l->width, l->height, a);
    for (size_t i = 0; l->extra == ADDED && i < n; i++)
        a[i] += v[4][l->channels_first ? i / (l->width * l->height) : i % l->in];
    clamp6(a, n);
    on_cpu(l, a, v[2], NULL, width, height, b);
    clamp6(b, m);
    on_cpu(&last, b, v[3], NULL, width, height, out);
    free(a), free(b);
}

static bool run(id<MTLCommandQueue> queue, const struct layer *l) {
    const MPSDataType type = l->is_float ? MPSDataTypeFloat32 : MPSDataTypeFloat16;
    const int k = l->kernel, groups = l->kind == DEPTHWISE ? 1 : groups_of(l), in = separable(l) ? 64 : l->in;
    NSArray *shape_a, *shape_b, *shape_bias = @[ @1 ];
    if (l->kind == PRODUCT) {
        shape_a = @[ @(l->out), @(l->height), @(l->in) ];
        shape_b = @[ @(l->out), @(l->in), @(l->width) ];
    } else {
        shape_a = l->channels_first ? @[ @1, @(in), @(l->height), @(l->width) ] : @[ @1, @(l->height), @(l->width), @(in) ];
        shape_b = l->kind == DEPTHWISE ? @[ @(k), @(k), @(l->in), @1 ] : @[ @(k), @(k), @(l->in / groups), @(l->out) ];
        shape_bias = l->channels_first ? @[ @1, @(l->out), @1, @1 ] : @[ @1, @1, @1, @(l->out) ];
    }
    float *a = values(count(shape_a)), *b = values(count(shape_b)), *bias = values(l->out);
    float *fed = a, *first_weights = separable(l) ? values(64 * l->in) : NULL, *last_weights = separable(l) ? values(64 * l->out) : NULL;
    if (l->extra == FROM_TURNED) {
        fed = other_order(a, l->width, l->height, in, l->channels_first);
        shape_a = l->channels_first ? @[ @1, @(l->height), @(l->width), @(in) ] : @[ @1, @(in), @(l->height), @(l->width) ];
    }

    MPSGraph *graph = [MPSGraph new];
    MPSGraphTensor *(^constant)(const float *, NSArray *) = ^(const float *v, NSArray *shape) {
        return [graph constantWithData:from_floats(v, count(shape), l->is_float) shape:shape dataType:type];
    };
    MPSGraphTensorData *(^feed)(const float *, NSArray *) = ^(const float *v, NSArray *shape) {
        NSData *d = from_floats(v, count(shape), l->is_float);
        id<MTLBuffer> buffer = [queue.device newBufferWithBytes:d.bytes length:d.length options:0];
        return [[MPSGraphTensorData alloc] initWithMTLBuffer:buffer shape:shape dataType:type];
    };
    MPSGraphTensor *source = [graph placeholderWithShape:shape_a dataType:type name:nil], *result;
    NSMutableDictionary *feeds = [@{source : feed(fed, shape_a)} mutableCopy];
    const MPSGraphTensorNamedDataLayout layout =
        l->channels_first ? MPSGraphTensorNamedDataLayoutNCHW : MPSGraphTensorNamedDataLayoutNHWC;
    const MPSGraphPaddingStyle style = l->padding == SAME    ? MPSGraphPaddingStyleTF_SAME
                                       : l->padding == VALID ? MPSGraphPaddingStyleTF_VALID
                                                             : MPSGraphPaddingStyleExplicit;
    if (l->extra == FROM_TURNED) {
        source = [graph transposeTensor:source dimension:l->channels_first ? 2 : 1 withDimension:l->channels_first ? 3 : 2 name:nil];
        source = [graph transposeTensor:source dimension:l->channels_first ? 1 : 2 withDimension:l->channels_first ? 2 : 3 name:nil];
    }
    MPSGraphTensor *(^point)(MPSGraphTensor *, const float *, int, int) = ^(MPSGraphTensor *t, const float *v, int from, int to) {
        MPSGraphConvolution2DOpDescriptor *d = [MPSGraphConvolution2DOpDescriptor
            descriptorWithStrideInX:1 strideInY:1 dilationRateInX:1 dilationRateInY:1 groups:1 paddingStyle:MPSGraphPaddingStyleTF_VALID
                         dataLayout:layout weightsLayout:MPSGraphTensorNamedDataLayoutHWIO];
        return [graph convolution2DWithSourceTensor:t weightsTensor:constant(v, @[ @1, @1, @(from), @(to) ]) descriptor:d name:nil];
    };
    MPSGraphTensor *(^six)(MPSGraphTensor *) = ^(MPSGraphTensor *t) {
        return [graph clampWithTensor:t minValueTensor:[graph constantWithScalar:0 dataType:type]
                       maxValueTensor:[graph constantWithScalar:6 dataType:type] name:nil];
    };
    if (separable(l)) {
        source = point(source, first_weights, 64, l->in);
        if (l->extra == ADDED)
            source = [graph additionWithPrimaryTensor:source secondaryTensor:constant(bias, shape_bias) name:nil];
        source = six(source);
    }
    if (l->kind == PRODUCT) {
        MPSGraphTensor *second = [graph placeholderWithShape:shape_b dataType:type name:nil];
        feeds[second] = feed(b, shape_b);
        result = [graph matrixMultiplicationWithPrimaryTensor:source secondaryTensor:second name:nil];
        if (l->extra)
            result = [graph additionWithPrimaryTensor:result secondaryTensor:[graph constantWithScalar:.5 dataType:type] name:nil];
    } else if (l->kind == DEPTHWISE) {
        MPSGraphDepthwiseConvolution2DOpDescriptor *d = [MPSGraphDepthwiseConvolution2DOpDescriptor
            descriptorWithStrideInX:l->stride strideInY:l->stride dilationRateInX:l->dilation dilationRateInY:l->dilation
                        paddingLeft:2 paddingRight:0 paddingTop:1 paddingBottom:3 paddingStyle:style dataLayout:layout
                      weightsLayout:MPSGraphTensorNamedDataLayoutHWIO];
        result = [graph depthwiseConvolution2DWithSourceTensor:source weightsTensor:constant(b, shape_b) descriptor:d name:nil];
    } else {
        MPSGraphConvolution2DOpDescriptor *d = [MPSGraphConvolution2DOpDescriptor
            descriptorWithStrideInX:l->stride strideInY:l->stride dilationRateInX:l->dilation dilationRateInY:l->dilation
                             groups:groups paddingLeft:2 paddingRight:0 paddingTop:1 paddingBottom:3 paddingStyle:style
                         dataLayout:layout weightsLayout:MPSGraphTensorNamedDataLayoutHWIO];
        result = [graph convolution2DWithSourceTensor:source weightsTensor:constant(b, shape_b) descriptor:d name:nil];
    }
    if (l->extra == BIAS && l->kind != PRODUCT) {
        result = [graph additionWithPrimaryTensor:result secondaryTensor:constant(bias, shape_bias) name:nil];
        result = [graph reLUWithTensor:result name:nil];
    }
    const int down = l->channels_first ? 2 : 1;
    if (l->extra == SHUFFLED)
        result = [graph depthToSpace2DTensor:result widthAxis:down + 1 heightAxis:down depthAxis:l->channels_first ? 1 : 3
                                   blockSize:2 usePixelShuffleOrder:YES name:nil];
    else if (l->extra == TURNED)
        result = [graph transposeTensor:result dimension:1 withDimension:3 name:nil];
    else if (l->extra == FLAT)
        result = [graph reshapeTensor:result withShape:@[ @1, @-1, @(l->out) ] name:nil];
    else if (separable(l))
        result = point(six(result), last_weights, l->out, 64);

    MPSGraphTensorData *done = [graph runWithMTLCommandQueue:queue feeds:feeds targetTensors:@[ result ]
                                            targetOperations:nil][result];
    NSArray<NSNumber *> *shape = done.shape;
    const int width = l->kind == PRODUCT ? l->width : result_side(l, l->width, 2);
    const int height = l->kind == PRODUCT ? l->height : result_side(l, l->height, 4);
    const size_t n = count(shape);
    NSMutableData *got = [NSMutableData dataWithLength:n * (l->is_float ? 4 : 2)];
    [done.mpsndarray readBytes:got.mutableBytes strideBytes:nil];
    float *want = malloc(n * sizeof(*want));
    if (n != (size_t)width * height * (separable(l) ? 64 : l->out))
        return printf("FAIL a result of %zu values\n", n), false;
    if (separable(l))
        separable_on_cpu(l, (float *const[]){a, first_weights, b, last_weights, bias}, width, height, want);
    else
        on_cpu(l, a, b, bias, width, height, want);
    if (l->extra == SHUFFLED || l->extra == TURNED) {
        float *ordered = in_order(l, want, width, height);
        free(want);
        want = ordered;
    }

    double largest = 0, error = 0;
    for (size_t i = 0; i < n; i++) {
        const double v = l->is_float ? ((const float *)got.bytes)[i] : ((const __fp16 *)got.bytes)[i];
        largest = fmax(largest, fabs(want[i]));
        error = isfinite(v) ? fmax(error, fabs(v - want[i])) : INFINITY;
        if (error == INFINITY)
            break;
    }
    if (fed != a)
        free(fed);
    free(a), free(b), free(bias), free(want), free(first_weights), free(last_weights);
    const bool ok = error <= largest * (l->is_float ? 1e-5 : 2e-3);
    printf("%s %-11s %dx%d, %d to %d", ok ? "ok  " : "FAIL", kKinds[l->kind], l->width, l->height, l->in, l->out);
    if (l->kind != PRODUCT)
        printf(", kernel %d, stride %d, dilation %d, channels %s", k, l->stride, l->dilation, l->channels_first ? "first" : "last");
    printf("%s, %s: error %.1e\n", kExtras[l->extra],
           l->is_float ? "float" : "half", error / largest);
    return ok;
}

// A blur of a picture of 101 x 67 pixels: format 0 has 8 bits per channel, 1 16-bit and 2 32-bit floats. moved: with an
// offset, a clip rectangle and a bias.
static bool blur(id<MTLCommandQueue> queue, int format, bool clamp, int size, bool moved) {
    enum { W = 101, H = 67, N = W * H * 4 };
    static const MTLPixelFormat kFormats[] = {MTLPixelFormatRGBA8Unorm, MTLPixelFormatRGBA16Float, MTLPixelFormatRGBA32Float};
    const size_t row = W * (size_t[]){4, 8, 16}[format];
    float across[19], weights[19 * 19];
    for (int i = 0; i < size; i++)
        across[i] = expf(-(i - size / 2) * (i - size / 2) / 18.f) / 7.7f;
    for (int i = 0; i < size * size; i++)
        weights[i] = across[i % size] * across[i / size];
    MPSImageConvolution *filter = [[MPSImageConvolution alloc] initWithDevice:queue.device kernelWidth:size
                                                                 kernelHeight:size weights:weights];
    filter.edgeMode = clamp ? MPSImageEdgeModeClamp : MPSImageEdgeModeZero;
    MTLRegion clip = MTLRegionMake2D(0, 0, W, H);
    if (moved) {
        filter.offset = (MPSOffset){3, -2, 0};
        filter.clipRect = clip = MTLRegionMake2D(5, 7, 50, 41);
        filter.bias = 0.1f;
    }
    MTLTextureDescriptor *t = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kFormats[format] width:W height:H mipmapped:NO];
    t.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    id<MTLTexture> from = [queue.device newTextureWithDescriptor:t], to = [queue.device newTextureWithDescriptor:t];
    float *in = values(N);
    void *data = calloc(H, row);
    [to replaceRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0 withBytes:data bytesPerRow:row];
    for (int i = 0; i < N; i++) {
        in[i] = fabsf(in[i]) - floorf(fabsf(in[i]));
        if (format == 0)
            in[i] = (((uint8_t *)data)[i] = in[i] * 255) / 255.f;
        else if (format == 1)
            in[i] = ((__fp16 *)data)[i] = in[i];
        else
            ((float *)data)[i] = in[i];
    }
    [from replaceRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0 withBytes:data bytesPerRow:row];
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    [filter encodeToCommandBuffer:commands sourceTexture:from destinationTexture:to];
    [commands commit];
    [commands waitUntilCompleted];
    [to getBytes:data bytesPerRow:row fromRegion:MTLRegionMake2D(0, 0, W, H) mipmapLevel:0];
    double error = commands.error ? INFINITY : 0;
    for (int i = 0; i < N; i++) {
        const int x = i / 4 % W - (int)clip.origin.x, y = i / 4 / W - (int)clip.origin.y;
        double want = 0;
        if (x >= 0 && y >= 0 && x < (int)clip.size.width && y < (int)clip.size.height) {
            for (int k = 0; k < size * size; k++) {
                int sx = x + (int)filter.offset.x + k % size - size / 2, sy = y + (int)filter.offset.y + k / size - size / 2;
                if (clamp)
                    sx = sx < 0 ? 0 : sx >= W ? W - 1 : sx, sy = sy < 0 ? 0 : sy >= H ? H - 1 : sy;
                if (sx >= 0 && sy >= 0 && sx < W && sy < H)
                    want += weights[k] * in[(sy * W + sx) * 4 + i % 4];
            }
            want += filter.bias;
            want = format == 0 && want > 1 ? 1 : want;
        }
        const double got = format == 0 ? ((uint8_t *)data)[i] / 255. : format == 1 ? ((__fp16 *)data)[i] : ((float *)data)[i];
        error = fmax(error, fabs(got - want));
    }
    free(in), free(data);
    const bool ok = error <= (const double[]){1.1 / 255, 2e-3, 1e-5}[format];
    printf("%s blur of %d x %d pixels, %s, %s%s: error %.1e\n", ok ? "ok  " : "FAIL", size, size,
           (const char *[]){"8 bits", "half", "float"}[format], clamp ? "clamp" : "zero", moved ? ", moved" : "", error);
    return ok;
}

int main(void) {
    id<MTLCommandQueue> queue = [MTLCreateSystemDefaultDevice() newCommandQueue];
    const int layers = sizeof(kLayers) / sizeof(kLayers[0]);
    int failed = 0;
    for (int i = 0; i < layers; i++)
        @autoreleasepool {
            failed += !run(queue, &kLayers[i]);
        }
    for (int i = 0; i < 36; i++)
        @autoreleasepool {
            failed += !blur(queue, i / 12, i / 6 % 2, 11 + i / 2 % 3 * 4, i % 2);
        }
    printf("%s: %d of %d cases wrong\n", failed ? "FAIL" : "PASS", failed, layers + 36);
    return failed != 0;
}
