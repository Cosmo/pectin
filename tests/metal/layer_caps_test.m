// Check drawable presentation, descriptor validation and device capabilities without V3D.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <IOSurface/IOSurface.h>
#import <objc/runtime.h>
#include <dlfcn.h>
static int fails = 0;
#define CHECK(c, ...) do { printf((c) ? "ok   " : "FAIL "); printf(__VA_ARGS__); printf("\n"); if (!(c)) ++fails; } while (0)
static int gPresents = 0; static IMP gOrigPresent;
static void hookPresent(id self, SEL _cmd) { ++gPresents; ((void (*)(id, SEL))gOrigPresent)(self, _cmd); }
@interface NSObject (SPI)
- (BOOL)supportsFeatureSet:(NSUInteger)fs;
@end
int main(int argc, char **argv) { setbuf(stdout, NULL); @autoreleasepool {
  if (argc < 2 || !dlopen(argv[1], RTLD_NOW)) { printf("dlopen failed\n"); return 2; }
  id dev = (__bridge id)CFBridgingRetain(class_createInstance(objc_getClass(PECTIN_DEVICE_CLASS), 0));
  Class TexC = objc_getClass("PectinV3DTexture"), CbC = objc_getClass("PectinV3DCommandBuffer");
  // --- C10 with a real CAMetalLayer
  Method pm = class_getInstanceMethod(objc_getClass("CAMetalDrawable"), @selector(present));
  gOrigPresent = method_setImplementation(pm, (IMP)hookPresent);
  CAMetalLayer *layer = [CAMetalLayer layer];
  layer.device = dev; layer.pixelFormat = MTLPixelFormatBGRA8Unorm; layer.drawableSize = CGSizeMake(64, 48);
  id<CAMetalDrawable> d = [layer nextDrawable];
  CHECK(d != nil, "CAMetalLayer nextDrawable on the V3D device (%s)", d ? class_getName([(id)d class]) : "nil");
  if (d) {
    id t = d.texture;
    CHECK([t isKindOfClass:TexC] && [t width] == 64 && [t height] == 48 && [t iosurface] != NULL,
          "drawable texture is the device's IOSurface texture (%s %lux%lu)", class_getName([t class]), (unsigned long)[t width], (unsigned long)[t height]);
    id cb = [CbC new];
    [(id<MTLCommandBuffer>)cb presentDrawable:d];
    CHECK(gPresents == 0, "not presented before commit");
    [(id<MTLCommandBuffer>)cb commit];
    CHECK(gPresents == 1, "presented by commit (CAMetalDrawable -present called %d time)", gPresents);
  }
  // Other processes look for new contents by a surface's seed. Apple's driver raises it by one for each write.
  IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)@{
      (id)kIOSurfaceWidth: @64, (id)kIOSurfaceHeight: @48, (id)kIOSurfaceBytesPerElement: @4,
      (id)kIOSurfacePixelFormat: @((uint32_t)'BGRA')});
  MTLTextureDescriptor *sd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:48 mipmapped:NO];
  id<MTLTexture> st = [dev newTextureWithDescriptor:sd iosurface:surface plane:0];
  static uint32_t pixels[64 * 48];
  uint32_t seed = IOSurfaceGetSeed(surface);
  [st replaceRegion:MTLRegionMake2D(0, 0, 64, 48) mipmapLevel:0 withBytes:pixels bytesPerRow:64 * 4];
  CHECK(st && IOSurfaceGetSeed(surface) == seed + 1, "a write raises the surface's seed by one");
  [st getBytes:pixels bytesPerRow:64 * 4 fromRegion:MTLRegionMake2D(0, 0, 64, 48) mipmapLevel:0];
  CHECK(IOSurfaceGetSeed(surface) == seed + 1, "a read does not");
  st = nil;
  CFRelease(surface);
  // Unsupported application descriptors
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:64 mipmapped:YES];
  id ok2d = [dev newTextureWithDescriptor:td];
  CHECK(ok2d && [ok2d mipmapLevelCount] == 7, "2D BGRA8 with mipmaps made (%lu levels)", (unsigned long)[ok2d mipmapLevelCount]);
  td.textureType = MTLTextureType2DArray; td.arrayLength = 4;
  id arr = [dev newTextureWithDescriptor:td];
  CHECK(arr && [arr textureType] == MTLTextureType2DArray && [arr arrayLength] == 4, "2D array made");
  MTLTextureDescriptor *cube = [MTLTextureDescriptor textureCubeDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm size:32 mipmapped:NO];
  id cb = [dev newTextureWithDescriptor:cube];
  CHECK(cb && [cb textureType] == MTLTextureTypeCube, "cube made");
  MTLTextureDescriptor *ms = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:64 height:64 mipmapped:NO];
  ms.textureType = MTLTextureType2DMultisample; ms.sampleCount = 4;
  CHECK([dev newTextureWithDescriptor:ms] != nil, "4x multisample made");
  static const uint8_t bcs[] = {130, 131, 132, 133, 134, 135, 140, 141, 142, 143, 150, 151, 152, 153};
  int bcsMade = 0;
  for (size_t i = 0; i < sizeof bcs; ++i) {
    // 22x9 texels: 6x3 blocks
    const NSUInteger row = 6 * (bcs[i] < 132 || bcs[i] == 140 || bcs[i] == 141 ? 8 : 16);
    uint8_t in[288], out[288] = {0};
    for (int n = 0; n < 288; ++n) in[n] = (uint8_t)(n * 37 + bcs[i]);
    id<MTLTexture> t = [dev newTextureWithDescriptor:[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:(MTLPixelFormat)bcs[i] width:22 height:9 mipmapped:YES]];
    [t replaceRegion:MTLRegionMake2D(0, 0, 22, 9) mipmapLevel:0 withBytes:in bytesPerRow:row];
    [t getBytes:out bytesPerRow:row fromRegion:MTLRegionMake2D(0, 0, 22, 9) mipmapLevel:0];
    bcsMade += t && !memcmp(in, out, 3 * row);
  }
  CHECK(bcsMade == 14, "all 14 BC formats made, written and read back (%d)", bcsMade);
  MTLTextureDescriptor *yp = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:(MTLPixelFormat)500 width:64 height:64 mipmapped:NO];
  CHECK([dev newTextureWithDescriptor:yp] == nil, "2-plane Y'CbCr without an IOSurface refused");
  MTLTextureDescriptor *d32 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:64 height:64 mipmapped:NO];
  CHECK([dev newTextureWithDescriptor:d32] != nil, "Depth32Float made");
  MTLTextureDescriptor *d16 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth16Unorm width:9 height:7 mipmapped:NO];
  id<MTLTexture> z = [dev newTextureWithDescriptor:d16];
  uint16_t zin[63], zout[63] = {0};
  for (int i = 0; i < 63; ++i) zin[i] = (uint16_t)(i * 1031);
  [z replaceRegion:MTLRegionMake2D(0, 0, 9, 7) mipmapLevel:0 withBytes:zin bytesPerRow:18];
  [z getBytes:zout bytesPerRow:18 fromRegion:MTLRegionMake2D(0, 0, 9, 7) mipmapLevel:0];
  CHECK(z && !memcmp(zin, zout, sizeof zin), "Depth16Unorm made, written and read back");
  // 25x23 texels in blocks of 6x5: 5 blocks across, 5 down
  MTLTextureDescriptor *as = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatASTC_6x5_LDR width:25 height:23 mipmapped:NO];
  id<MTLTexture> astc = [dev newTextureWithDescriptor:as];
  uint8_t ain[400], aout[400] = {0};
  for (int i = 0; i < 400; ++i) ain[i] = (uint8_t)(i * 7 + 1);
  [astc replaceRegion:MTLRegionMake2D(0, 0, 25, 23) mipmapLevel:0 withBytes:ain bytesPerRow:80];
  [astc getBytes:aout bytesPerRow:80 fromRegion:MTLRegionMake2D(0, 0, 25, 23) mipmapLevel:0];
  CHECK(astc && !memcmp(ain, aout, sizeof ain), "ASTC 6x5 made, written and read back");
  int made = 0;
  for (NSUInteger f = MTLPixelFormatASTC_4x4_sRGB; f <= MTLPixelFormatASTC_12x12_LDR; ++f) {
    if (f == 191 || (f > MTLPixelFormatASTC_12x12_sRGB && f < MTLPixelFormatASTC_4x4_LDR) || f == 209) continue;
    as.pixelFormat = f;
    made += [dev newTextureWithDescriptor:as] != nil;
  }
  CHECK(made == 28, "all 28 ASTC LDR and sRGB formats made (%d)", made);
  // Application feature queries
  CHECK([dev supportsFamily:MTLGPUFamilyCommon1] && ![dev supportsFamily:MTLGPUFamilyCommon2] && ![dev supportsFamily:MTLGPUFamilyCommon3] &&
        ![dev supportsFamily:MTLGPUFamilyMac2] && ![dev supportsFamily:MTLGPUFamilyApple1] && ![dev supportsFamily:MTLGPUFamilyMetal3], "families: Common1 only");
  CHECK(![dev supportsFeatureSet:10000], "macOS_GPUFamily1_v1 NO");
  CHECK([dev supportsTextureSampleCount:1] && [dev supportsTextureSampleCount:4] && ![dev supportsTextureSampleCount:2], "sample counts: 1 and 4");
  CHECK([(id<MTLDevice>)dev argumentBuffersSupport] == MTLArgumentBuffersTier1, "argument buffers Tier 1");
  CHECK(![(id<MTLDevice>)dev supports32BitFloatFiltering] && [(id<MTLDevice>)dev supports32BitMSAA], "no 32-bit float filtering, 32-bit MSAA");
  printf(fails ? "FAILED: %d\n" : "PASSED\n", fails);
  return fails != 0; } }
