// Vectors of 8 and 16-bit values in buffers, read and written at every alignment their type allows, in compute kernels
// and by a vertex function. Pectin's compiler makes one 32-bit access of them where it can. The bytes around and
// between the vectors have to stay as they are. Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation small_vectors.m -o small_vectors
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>

enum { THREADS = 200, EDGE = 64 };                        // EDGE: bytes before and after the vectors
enum part { WHOLE, FIRST_TWICE, SOME_THREADS };           // FIRST_TWICE: the last value isn't needed from the source

static const struct type {
    const char *name;
    int values, bytes;                                    // per value
    bool is_half;
    int size;
} kTypes[] = {
    {"uchar2", 2, 1, false, 2},        {"uchar3", 3, 1, false, 4},         {"uchar4", 4, 1, false, 4},
    {"packed_uchar3", 3, 1, false, 3}, {"packed_uchar4", 4, 1, false, 4},  {"ushort2", 2, 2, false, 4},
    {"ushort3", 3, 2, false, 8},       {"ushort4", 4, 2, false, 8},        {"packed_ushort3", 3, 2, false, 6},
    {"packed_ushort4", 4, 2, false, 8}, {"half2", 2, 2, true, 4},          {"half3", 3, 2, true, 8},
    {"half4", 4, 2, true, 8},          {"packed_half3", 3, 2, true, 6},    {"packed_half4", 4, 2, true, 8},
};
static id<MTLCommandQueue> gQueue;

static void fill(uint8_t *to, size_t n, bool is_half) {
    for (size_t i = 0; i < n; i++)
        to[i] = rand();
    for (size_t i = 0; is_half && i < n / 2; i++)
        ((__fp16 *)to)[i] = rand() % 2000 / 8.f;
}

static void add(const struct type *t, uint8_t *to, const uint8_t *from) {
    if (t->is_half)
        *(__fp16 *)to = *(const __fp16 *)from + 1;
    else if (t->bytes == 2)
        *(uint16_t *)to = *(const uint16_t *)from + 3;
    else
        *to = *from + 3;
}

static id<MTLLibrary> library(NSString *source) {
    NSError *error = nil;
    id<MTLLibrary> made = [gQueue.device newLibraryWithSource:source options:nil error:&error];
    if (!made)
        printf("%s\n", error.description.UTF8String);
    return made;
}

static bool kernel(const struct type *t, int step, enum part part, int offset, id<MTLComputePipelineState> p) {
    const size_t apart = (size_t)step * t->size, length = EDGE + THREADS * apart + EDGE;
    id<MTLBuffer> in = [gQueue.device newBufferWithLength:length options:0], out = [gQueue.device newBufferWithLength:length options:0];
    fill(in.contents, length, t->is_half);
    memset(out.contents, 0xa5, length);
    uint8_t *want = malloc(length);
    memset(want, 0xa5, length);
    for (int i = 0; i < THREADS; i++)
        for (int v = 0; v < t->values && !(part == SOME_THREADS && i % 3 == 1); v++) {
            const size_t at = offset + i * apart;
            add(t, want + at + v * t->bytes, (const uint8_t *)in.contents + at + (part == FIRST_TWICE && v == t->values - 1 ? 0 : v) * t->bytes);
        }
    id<MTLCommandBuffer> commands = [gQueue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:p];
    [encoder setBuffer:in offset:offset atIndex:0];
    [encoder setBuffer:out offset:offset atIndex:1];
    [encoder setBytes:&step length:4 atIndex:2];
    [encoder dispatchThreads:MTLSizeMake(THREADS, 1, 1) threadsPerThreadgroup:MTLSizeMake(16, 1, 1)];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    size_t wrong = commands.error != nil;
    const uint8_t *got = out.contents;
    for (size_t i = 0; i < length; i++) {
        // the fourth value of a vector of three may hold anything
        const bool inside = i >= (size_t)offset && i < offset + THREADS * apart;
        const size_t within = inside ? (i - offset) % apart : 0;
        if (got[i] != want[i] && !(within >= (size_t)t->values * t->bytes && within < (size_t)t->size))
            wrong++;
    }
    free(want);
    if (wrong)
        printf("FAIL %s, every %d, part %d, offset %d: %zu bytes wrong\n", t->name, step, part, offset, wrong);
    return !wrong;
}

// The vertices are points, one per pixel, with the values as their color.
static bool vertices(const struct type *t, int offset, id<MTLRenderPipelineState> p) {
    const size_t length = EDGE + THREADS * t->size + EDGE;
    id<MTLBuffer> in = [gQueue.device newBufferWithLength:length options:0];
    fill(in.contents, length, t->is_half);
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:THREADS height:1 mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget;
    id<MTLTexture> target = [gQueue.device newTextureWithDescriptor:d];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLCommandBuffer> commands = [gQueue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    [encoder setRenderPipelineState:p];
    [encoder setVertexBuffer:in offset:offset atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypePoint vertexStart:0 vertexCount:THREADS];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    float got[THREADS][4];
    [target getBytes:got bytesPerRow:sizeof(got) fromRegion:MTLRegionMake2D(0, 0, THREADS, 1) mipmapLevel:0];
    int wrong = commands.error != nil;
    for (int i = 0; i < THREADS; i++)
        for (int v = 0; v < t->values; v++) {
            const uint8_t *at = (const uint8_t *)in.contents + offset + i * t->size + v * t->bytes;
            wrong += got[i][v] != (t->is_half ? *(const __fp16 *)at : t->bytes == 2 ? *(const uint16_t *)at : *at);
        }
    if (wrong)
        printf("FAIL %s in a vertex function, offset %d: %d values wrong\n", t->name, offset, wrong);
    return !wrong;
}

int main(void) {
    gQueue = [MTLCreateSystemDefaultDevice() newCommandQueue];
    int cases = 0, failed = 0;
    for (unsigned k = 0; k < sizeof(kTypes) / sizeof(kTypes[0]); k++)
        @autoreleasepool {
            const struct type *t = &kTypes[k];
            const bool packed = !strncmp(t->name, "packed_", 7);
            const char *plain = t->name + (packed ? 7 : 0);
            const char *const fourth[] = {"", "0, 0", "0", ""};
            NSString *source = [NSString stringWithFormat:
                @"#include <metal_stdlib>\nusing namespace metal;\n"
                 "constant int part [[function_constant(0)]];\n"
                 "kernel void copy(device const %1$s *in [[buffer(0)]], device %1$s *out [[buffer(1)]],"
                 " constant int &step [[buffer(2)]], uint i [[thread_position_in_grid]]) {"
                 " %2$s v = %2$s(in[i * step]); if (part == 1) v[%3$d] = v[0];"
                 " if (part != 2 || i %% 3 != 1) out[i * step] = v + %2$s(%4$d); }\n"
                 "struct Point { float4 at [[position]]; float size [[point_size]]; float4 color [[flat]]; };\n"
                 "vertex Point points(device const %1$s *in [[buffer(0)]], uint i [[vertex_id]]) {"
                 " const %2$s v = %2$s(in[i]);"
                 " return { float4((i + 0.5f) / %5$d * 2 - 1, 0, 0, 1), 1, float4(float%6$d(v)%7$s%8$s) }; }\n"
                 "fragment float4 color(Point p [[stage_in]]) { return p.color; }\n",
                t->name, plain, t->values - 1, t->is_half ? 1 : 3, THREADS, t->values, t->values < 4 ? ", " : "", fourth[t->values - 1]];
            id<MTLLibrary> lib = library(source);
            if (!lib)
                return 1;
            NSError *error = nil;
            const int apart = packed ? t->bytes : t->size;
            for (int part = WHOLE; part <= SOME_THREADS; part++) {
                MTLFunctionConstantValues *constants = [MTLFunctionConstantValues new];
                [constants setConstantValue:&part type:MTLDataTypeInt atIndex:0];
                id<MTLFunction> f = [lib newFunctionWithName:@"copy" constantValues:constants error:&error];
                id<MTLComputePipelineState> p = f ? [gQueue.device newComputePipelineStateWithFunction:f error:&error] : nil;
                for (int step = 1; step <= 2; step++)
                    for (int offset = 0; offset < 32; offset += apart, cases++)
                        @autoreleasepool {
                            failed += !p || !kernel(t, step, part, offset, p);
                        }
            }
            MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = [lib newFunctionWithName:@"points"];
            d.fragmentFunction = [lib newFunctionWithName:@"color"];
            d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
            d.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
            id<MTLRenderPipelineState> p = [gQueue.device newRenderPipelineStateWithDescriptor:d error:&error];
            for (int offset = 0; offset < 8; offset += apart, cases++)
                @autoreleasepool {
                    failed += !p || !vertices(t, offset, p);
                }
            if (error)
                printf("%s: %s\n", t->name, error.description.UTF8String);
        }
    printf("%s: %d of %d cases wrong\n", failed ? "FAIL" : "PASS", failed, cases);
    return failed != 0;
}
