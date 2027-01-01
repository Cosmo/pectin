// Sample a two-plane 10-bit video image through views of its texture. They must give the colors of
// the texture itself, as on Apple's GPUs. No screen required.
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

enum { W = 64, H = 32 };
static NSString *source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void look(texture2d<float> image [[texture(0)]], device float4 *out [[buffer(0)]],"
     " uint2 at [[thread_position_in_grid]]) {"
     " constexpr sampler s(filter::linear);"
     " out[at.y*64+at.x]=image.sample(s,(float2(at)+0.5f)/float2(64,32)); }\n";

int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> queue = [d newCommandQueue];
        NSError *err = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:source options:nil error:&err];
        id<MTLComputePipelineState> look = lib ? [d newComputePipelineStateWithFunction:
            [lib newFunctionWithName:@"look"] error:&err] : nil;
        CVPixelBufferRef picture = NULL;
        CVPixelBufferCreate(NULL, W, H, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, (__bridge CFDictionaryRef)@{
            (id)kCVPixelBufferIOSurfacePropertiesKey: @{}, (id)kCVPixelBufferMetalCompatibilityKey: @YES }, &picture);
        if (!look || !picture) { NSLog(@"%@", err); return 1; }
        IOSurfaceRef surface = CVPixelBufferGetIOSurface(picture);
        IOSurfaceLock(surface, 0, NULL);
        for (size_t p = 0; p < 2; p++) {
            uint8_t *base = IOSurfaceGetBaseAddressOfPlane(surface, p);
            const size_t pitch = IOSurfaceGetBytesPerRowOfPlane(surface, p);
            for (size_t y = 0; y < IOSurfaceGetHeightOfPlane(surface, p); y++)
                for (size_t x = 0; x < W; x++)   /* 10 bits at the top of each 16; Cb rises, Cr falls */
                    ((uint16_t *)(base + y * pitch))[x] = (uint16_t)((p && (x & 1) ? 900 - x * 8 : 100 + x * 8 + y) << 6);
        }
        IOSurfaceUnlock(surface, 0, NULL);
        const MTLPixelFormat raw = (MTLPixelFormat)543;   /* the values of an 'x420' image, without a conversion */
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:raw width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
        id<MTLTexture> whole = [d newTextureWithDescriptor:td iosurface:surface plane:0];
        const NSRange one = NSMakeRange(0, 1);
        id<MTLTexture> array = [whole newTextureViewWithPixelFormat:raw textureType:MTLTextureType2DArray levels:one slices:one];
        id<MTLTexture> view = [array newTextureViewWithPixelFormat:raw textureType:MTLTextureType2D levels:one slices:one];
        if (!whole || !view || view == whole) { puts("no texture or view"); return 1; }
        id<MTLTexture> textures[] = { whole, view };
        id<MTLBuffer> out[2];
        for (int i = 0; i < 2; i++) {
            out[i] = [d newBufferWithLength:W * H * 16 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> work = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [work computeCommandEncoder];
            [encoder setComputePipelineState:look];
            [encoder setTexture:textures[i] atIndex:0];
            [encoder setBuffer:out[i] offset:0 atIndex:0];
            [encoder dispatchThreads:MTLSizeMake(W, H, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
            [encoder endEncoding];
            [work commit];
            [work waitUntilCompleted];
            if (work.error) { NSLog(@"%s: %@", i ? "view" : "texture", work.error); return 1; }
            const float *c = (const float *)out[i].contents + 4 * (10 * W + 20);
            printf("%-8s Cr %.3f Y' %.3f Cb %.3f\n", i ? "view" : "texture", c[0], c[1], c[2]);
        }
        const float *c = (const float *)out[0].contents + 4 * (10 * W + 20);
        const BOOL chroma = c[0] > c[2] && c[2] > 0.1f;
        const BOOL same = !memcmp(out[0].contents, out[1].contents, W * H * 16);
        printf("%s\n", chroma && same ? "PASSED" : chroma ? "FAILED: the view differs" : "FAILED: no chroma");
        CVPixelBufferRelease(picture);
        return !(chroma && same);
    }
}
