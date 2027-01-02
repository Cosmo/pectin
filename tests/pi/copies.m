// Copies and fills of any offset, size and pitch write the same bytes as the CPU, and none around them. Then measures
// large ones. Passes on an Apple GPU. No screen required.
// clang -O2 -fobjc-arc -framework Metal -framework Foundation copies.m -o copies
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach_time.h>
#include <stdio.h>

static id<MTLDevice> gDevice;
static id<MTLCommandQueue> gQueue;
static int gChecks, gFailed;
static uint32_t gRandom = 12345;

static uint32_t any(uint32_t n) {
    gRandom ^= gRandom << 13;
    gRandom ^= gRandom >> 17;
    gRandom ^= gRandom << 5;
    return gRandom % n;
}

static id<MTLBuffer> buffer(size_t bytes, bool private) {
    return [gDevice newBufferWithLength:bytes options:private ? MTLResourceStorageModePrivate : MTLResourceStorageModeShared];
}

static void blit(void (^work)(id<MTLBlitCommandEncoder>)) {
    id<MTLCommandBuffer> c = [gQueue commandBuffer];
    id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
    work(e);
    [e endEncoding];
    [c commit];
    [c waitUntilCompleted];
    if (c.error) {
        printf("FAIL: %s\n", c.error.description.UTF8String);
        gFailed++;
    }
}

static void check(bool right, NSString *what) {
    gChecks++;
    if (!right && ++gFailed <= 20) printf("FAIL %s\n", what.UTF8String);
}

static void copies(void) {
    const size_t bytes = 300000;
    id<MTLBuffer> from = buffer(bytes, false), to = buffer(bytes, false), between = buffer(bytes, true);
    uint8_t *right = malloc(bytes);
    for (int i = 0; i < 400; i++) @autoreleasepool {
        for (size_t k = 0; k < bytes; k += 4) *(uint32_t *)((char *)from.contents + k) = any(~0u);
        memset(to.contents, 0xee, bytes);
        memset(right, 0xee, bytes);
        const uint32_t unit = i % 4 == 0 ? 16 : i % 4 == 1 ? 4 : 1;
        const size_t a = any(5000) / unit * unit, b = any(5000) / unit * unit;
        const size_t n = unit + any(i % 3 ? 4000 : 280000) / unit * unit;
        blit(^(id<MTLBlitCommandEncoder> e) {
            [e copyFromBuffer:from sourceOffset:a toBuffer:between destinationOffset:a size:n];
            [e copyFromBuffer:between sourceOffset:a toBuffer:to destinationOffset:b size:n];
        });
        memcpy(right + b, (char *)from.contents + a, n);
        check(!memcmp(right, to.contents, bytes), [NSString stringWithFormat:@"copy of %zu bytes from %zu to %zu", n, a, b]);
    }
    for (int i = 0; i < 400; i++) @autoreleasepool {
        memset(to.contents, 0x11, bytes);
        memset(right, 0x11, bytes);
        const size_t a = any(3000), n = 1 + any(i % 3 ? 5000 : 290000);
        const uint8_t value = (uint8_t)any(256);
        blit(^(id<MTLBlitCommandEncoder> e) { [e fillBuffer:to range:NSMakeRange(a, n) value:value]; });
        memset(right + a, value, n);
        check(!memcmp(right, to.contents, bytes), [NSString stringWithFormat:@"fill of %zu bytes at %zu", n, a]);
    }
    free(right);
}

// buffer to texture, the whole texture and a part of it to another texture, and back to a buffer
static void textures(void) {
    static const struct { MTLPixelFormat format; uint32_t bytes; } kFormats[] = {
        {MTLPixelFormatR8Unorm, 1}, {MTLPixelFormatRG8Unorm, 2}, {MTLPixelFormatRGBA8Unorm, 4}, {MTLPixelFormatR32Float, 4},
        {MTLPixelFormatRGBA16Float, 8}, {MTLPixelFormatRGBA32Float, 16}};
    id<MTLBuffer> from = buffer(4 << 20, false), to = buffer(4 << 20, false);
    for (int i = 0; i < 240; i++) @autoreleasepool {
        const uint32_t size = kFormats[i % 6].bytes, width = i % 5 ? 1 + any(300) : 256, height = i % 5 ? 1 + any(200) : 128;
        const uint32_t row = width * size;
        const uint32_t pitch_in = i % 2 ? (row + 255) / 256 * 256 : row + size * any(9), pitch_out = (row + 15) / 16 * 16 + 16 * any(4);
        uint8_t *in = from.contents, *out = to.contents, *right = malloc(row * height);
        for (size_t k = 0; k < (size_t)pitch_in * height; k++) in[k] = (k * 7 + k / 5) % 50;   // a number in every format
        memset(out, 0x5a, (size_t)pitch_out * height);
        uint32_t x = any(width), y = any(height), w = 1 + any(width - x), h = 1 + any(height - y);
        if (i % 4 == 0) x = y = 0, w = width, h = height;
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kFormats[i % 6].format width:width height:height mipmapped:NO];
        d.storageMode = MTLStorageModePrivate;
        id<MTLTexture> first = [gDevice newTextureWithDescriptor:d], second = [gDevice newTextureWithDescriptor:d];
        const MTLOrigin zero = MTLOriginMake(0, 0, 0);
        const MTLSize all = MTLSizeMake(width, height, 1);
        blit(^(id<MTLBlitCommandEncoder> e) {
            [e copyFromBuffer:from sourceOffset:0 sourceBytesPerRow:pitch_in sourceBytesPerImage:pitch_in * height sourceSize:all
                    toTexture:first destinationSlice:0 destinationLevel:0 destinationOrigin:zero];
            [e copyFromTexture:first sourceSlice:0 sourceLevel:0 sourceOrigin:zero sourceSize:all
                     toTexture:second destinationSlice:0 destinationLevel:0 destinationOrigin:zero];
            [e copyFromTexture:first sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(x, y, 0) sourceSize:MTLSizeMake(w, h, 1)
                     toTexture:second destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(width - x - w, height - y - h, 0)];
            [e copyFromTexture:second sourceSlice:0 sourceLevel:0 sourceOrigin:zero sourceSize:all
                      toBuffer:to destinationOffset:0 destinationBytesPerRow:pitch_out destinationBytesPerImage:pitch_out * height];
        });
        for (uint32_t k = 0; k < height; k++) memcpy(right + k * row, in + k * pitch_in, row);
        for (uint32_t k = 0; k < h; k++)
            memcpy(right + (height - y - h + k) * row + (width - x - w) * size, in + (y + k) * pitch_in + x * size, w * size);
        bool same = true;
        for (uint32_t k = 0; k < height && same; k++) {
            same = !memcmp(right + k * row, out + k * pitch_out, row);
            for (uint32_t b = row; b < pitch_out && k + 1 < height && same; b++) same = out[k * pitch_out + b] == 0x5a;
        }
        free(right);
        check(same, [NSString stringWithFormat:@"texture of %ux%u, %u bytes per pixel, pitches %u and %u", width, height, size, pitch_in, pitch_out]);
    }
}

static void measure(const char *what, double bytes, void (^work)(id<MTLBlitCommandEncoder>)) {
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    double best = 1e9;
    for (int i = 0; i < 8; i++) @autoreleasepool {
        const uint64_t start = mach_absolute_time();
        blit(work);
        const double ms = (double)(mach_absolute_time() - start) * base.numer / base.denom / 1e6;
        if (ms < best) best = ms;
    }
    printf("%-34s %6.2f ms, %5.1f GB/s\n", what, best, bytes / best / 1e6);
}

int main(void) {
    @autoreleasepool {
        gDevice = MTLCreateSystemDefaultDevice();
        gQueue = [gDevice newCommandQueue];
        copies();
        textures();
        printf("%s: %d of %d checks failed\n", gFailed ? "FAIL" : "PASS", gFailed, gChecks);

        const size_t large = 64 << 20;
        id<MTLBuffer> a = buffer(large, true), b = buffer(large, true), pixels = buffer(1920 * 1080 * 4, false);
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1920 height:1080 mipmapped:NO];
        d.storageMode = MTLStorageModePrivate;
        id<MTLTexture> s = [gDevice newTextureWithDescriptor:d], t = [gDevice newTextureWithDescriptor:d];
        const MTLOrigin zero = MTLOriginMake(0, 0, 0);
        const MTLSize all = MTLSizeMake(1920, 1080, 1);
        const double picture = 1920 * 1080 * 4;
        measure("copy a buffer of 64 MB", large, ^(id<MTLBlitCommandEncoder> e) {
            [e copyFromBuffer:a sourceOffset:0 toBuffer:b destinationOffset:0 size:large];
        });
        measure("fill a buffer of 64 MB", large, ^(id<MTLBlitCommandEncoder> e) { [e fillBuffer:a range:NSMakeRange(0, large) value:0]; });
        measure("copy a texture of 1920x1080", picture, ^(id<MTLBlitCommandEncoder> e) { [e copyFromTexture:s toTexture:t]; });
        measure("copy a buffer to such a texture", picture, ^(id<MTLBlitCommandEncoder> e) {
            [e copyFromBuffer:pixels sourceOffset:0 sourceBytesPerRow:1920 * 4 sourceBytesPerImage:picture sourceSize:all
                    toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:zero];
        });
        measure("copy such a texture to a buffer", picture, ^(id<MTLBlitCommandEncoder> e) {
            [e copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:zero sourceSize:all
                      toBuffer:pixels destinationOffset:0 destinationBytesPerRow:1920 * 4 destinationBytesPerImage:picture];
        });
        return gFailed != 0;
    }
}
