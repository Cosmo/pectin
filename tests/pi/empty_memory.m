// New buffers and textures have to be empty, also when their memory was full of something else just before. The GPU, the
// CPU through a buffer, or the CPU in ordinary memory wrote it, and the GPU or the CPU looks first. Then measures how
// long new ones take. Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation empty_memory.m -o empty_memory
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <sys/mman.h>

enum writer { GPU_PRIVATE, GPU_SHARED, CPU_SHARED, CPU_ORDINARY, WRITERS };
static const char *const kWriters[WRITERS] = {"the GPU, private", "the GPU, shared", "the CPU", "the CPU, ordinary memory"};

static id<MTLDevice> gDevice;
static id<MTLCommandQueue> gQueue;
static id<MTLComputePipelineState> gFill, gCount, gCountTexture;
static int gChecks, gFailed;
static uint32_t gRandom = 12345;

static uint32_t any(uint32_t n) {
    gRandom ^= gRandom << 13;
    gRandom ^= gRandom >> 17;
    gRandom ^= gRandom << 5;
    return gRandom % n;
}

static id<MTLBuffer> buffer(size_t bytes, bool private) {
    return [gDevice newBufferWithLength:bytes
                                options:private ? MTLResourceStorageModePrivate : MTLResourceStorageModeShared];
}

static void compute(void (^work)(id<MTLComputeCommandEncoder>)) {
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    work(e);
    [e endEncoding];
    [c commit];
    [c waitUntilCompleted];
    if (c.error) {
        printf("FAIL: %s\n", c.error.description.UTF8String);
        gFailed++;
    }
}

static void fill(id<MTLBuffer> b) {
    compute(^(id<MTLComputeCommandEncoder> e) {
        [e setComputePipelineState:gFill];
        [e setBuffer:b offset:0 atIndex:0];
        [e dispatchThreads:MTLSizeMake(b.length / 4, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    });
}

// words that are not 0
static uint32_t seen_by_gpu(id<MTLBuffer> b, id<MTLTexture> t) {
    id<MTLBuffer> count = buffer(4, false);
    *(uint32_t *)count.contents = 0;
    compute(^(id<MTLComputeCommandEncoder> e) {
        [e setComputePipelineState:b ? gCount : gCountTexture];
        [e setBuffer:count offset:0 atIndex:1];
        if (b) {
            [e setBuffer:b offset:0 atIndex:0];
            [e dispatchThreads:MTLSizeMake(b.length / 4, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        } else {
            [e setTexture:t atIndex:0];
            [e dispatchThreads:MTLSizeMake(t.width, t.height, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        }
    });
    return *(const uint32_t *)count.contents;
}

static uint32_t seen_by_cpu(id<MTLBuffer> b) {
    const uint32_t *p = b.contents;
    uint32_t n = 0;
    for (size_t i = 0; i < b.length / 4; i++) n += p[i] != 0;
    return n;
}

static void round_of(size_t bytes) {
    const enum writer writer = any(WRITERS);
    const int count = 1 + any(bytes > 1 << 20 ? 2 : 8);
    @autoreleasepool {   // fill memory and give it back
        NSMutableArray *all = [NSMutableArray array];
        for (int i = 0; i < count; i++) {
            id<MTLBuffer> b = buffer(bytes, writer == GPU_PRIVATE);
            if (writer == CPU_SHARED) memset(b.contents, 0xa5, bytes);
            else fill(b);
            if (writer == GPU_SHARED) (void)seen_by_cpu(b);
            [all addObject:b];
        }
    }
    if (writer == CPU_ORDINARY) {
        void *p = mmap(NULL, bytes * count, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (p != MAP_FAILED) {
            memset(p, 0x5a, bytes * count);
            munmap(p, bytes * count);
        }
    }
    NSMutableArray *all = [NSMutableArray array];
    for (int i = 0; i < count; i++) {   // and take it again
        const bool private = any(2), cpu_first = !private && any(2);
        id<MTLBuffer> b = buffer(bytes, private);
        [all addObject:b];
        uint32_t cpu = cpu_first ? seen_by_cpu(b) : 0;
        const uint32_t gpu = seen_by_gpu(b, nil);
        if (!private && !cpu_first) cpu = seen_by_cpu(b);
        gChecks++;
        if (!gpu && !cpu) continue;
        printf("FAIL %s buffer of %zu KB, filled by %s, %s first: the GPU sees %u words, the CPU %u\n",
               private ? "private" : "shared", bytes >> 10, kWriters[writer], cpu_first ? "CPU" : "GPU", gpu, cpu);
        gFailed++;
    }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                 width:16 + any(1000)
                                                                                height:16 + any(600)
                                                                             mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead;
    d.storageMode = any(2) ? MTLStorageModePrivate : MTLStorageModeShared;
    const uint32_t pixels = seen_by_gpu(nil, [gDevice newTextureWithDescriptor:d]);
    gChecks++;
    if (pixels) {
        printf("FAIL texture of %lux%lu: the GPU sees %u pixels\n", (unsigned long)d.width, (unsigned long)d.height, pixels);
        gFailed++;
    }
}

static void measure(const char *what, id (^make)(void)) {
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    double best = 1e9;
    for (int i = 0; i < 10; i++) @autoreleasepool {
        const uint64_t start = mach_absolute_time();
        id made = make();
        const double ms = (double)(mach_absolute_time() - start) * base.numer / base.denom / 1e6;
        if (made && ms < best) best = ms;
    }
    printf("%-24s %7.3f ms\n", what, best);
}

int main(void) {
    @autoreleasepool {
        gDevice = MTLCreateSystemDefaultDevice();
        gQueue = [gDevice newCommandQueue];
        NSError *error = nil;
        id<MTLLibrary> l = [gDevice newLibraryWithSource:
            @"#include <metal_stdlib>\nusing namespace metal;\n"
             "kernel void fill(device uint *a [[buffer(0)]], uint i [[thread_position_in_grid]]) { a[i] = 0xa5000001 + i; }\n"
             "kernel void count(device const uint *a [[buffer(0)]], device atomic_uint *n [[buffer(1)]],"
             " uint i [[thread_position_in_grid]]) { if (a[i]) atomic_fetch_add_explicit(n, 1, memory_order_relaxed); }\n"
             "kernel void count_texture(texture2d<float> t [[texture(0)]], device atomic_uint *n [[buffer(1)]],"
             " uint2 p [[thread_position_in_grid]]) { if (any(t.read(p) != 0)) atomic_fetch_add_explicit(n, 1, memory_order_relaxed); }\n"
            options:nil error:&error];
        if (l) {
            gFill = [gDevice newComputePipelineStateWithFunction:[l newFunctionWithName:@"fill"] error:&error];
            gCount = [gDevice newComputePipelineStateWithFunction:[l newFunctionWithName:@"count"] error:&error];
            gCountTexture = [gDevice newComputePipelineStateWithFunction:[l newFunctionWithName:@"count_texture"] error:&error];
        }
        if (!gFill || !gCount || !gCountTexture) {
            printf("FAIL: %s\n", error.description.UTF8String);
            return 1;
        }
        id<MTLBuffer> full = buffer(65536, false);
        memset(full.contents, 0xa5, full.length);
        if (seen_by_gpu(full, nil) != 16384 || seen_by_cpu(full) != 16384) {
            puts("FAIL: the test doesn't see a full buffer");
            return 1;
        }
        for (int i = 0; i < 700; i++) @autoreleasepool { round_of((size_t)4096 << i % 7 * 2); }
        printf("%s: %d of %d checks failed\n", gFailed ? "FAIL" : "PASS", gFailed, gChecks);
        measure("shared buffer, 64 MB", ^id { return buffer(64 << 20, false); });
        measure("private buffer, 64 MB", ^id { return buffer(64 << 20, true); });
        measure("private buffer, 64 KB", ^id { return buffer(64 << 10, true); });
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                     width:1920 height:1080 mipmapped:NO];
        d.storageMode = MTLStorageModePrivate;
        measure("texture, 1920x1080", ^id { return [gDevice newTextureWithDescriptor:d]; });
        return gFailed != 0;
    }
}
