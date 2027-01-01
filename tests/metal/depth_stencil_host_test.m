// CPU access and copy checks of Depth32Float_Stencil8 textures without V3D. An image is depth in rows, then UIF stencil.
// tests/pi/depth_stencil_copies.m runs the copies on the GPU.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <dlfcn.h>
static int fails = 0;
#define CHECK(c, ...) do { if (c) printf("ok   " __VA_ARGS__); else { printf("FAIL " __VA_ARGS__); ++fails; } printf("\n"); } while (0)
enum { W = 65, H = 47, Levels = 3, Slices = 2 };
static const uint8_t *memory(id texture) {
  return *(const uint8_t **)((uint8_t *)(__bridge void *)texture + ivar_getOffset(class_getInstanceVariable(object_getClass(texture), "_contents")));
}
static float depth_at(NSUInteger x, NSUInteger y, NSUInteger k) { return (float)(k * 8192 + y * 128 + x + 1) / 65536; }
static uint8_t stencil_at(NSUInteger x, NSUInteger y, NSUInteger k) { return (uint8_t)(x * 7 + y * 13 + k * 31 + 1); }
// All samples of an image. Rows are 'pad' bytes longer than their samples.
static void put(id<MTLTexture> t, id<MTLTexture> s, NSUInteger level, NSUInteger slice, NSUInteger k) {
  const NSUInteger w = MAX(t.width >> level, 1), h = MAX(t.height >> level, 1), pad = 12;
  NSMutableData *z = [NSMutableData dataWithLength:(w * 4 + pad) * h], *b = [NSMutableData dataWithLength:(w + pad) * h];
  for (NSUInteger y = 0; y < h; ++y)
    for (NSUInteger x = 0; x < w; ++x) {
      const float v = depth_at(x, y, k);
      memcpy((uint8_t *)z.mutableBytes + y * (w * 4 + pad) + x * 4, &v, 4);
      ((uint8_t *)b.mutableBytes)[y * (w + pad) + x] = stencil_at(x, y, k);
    }
  const MTLRegion all = MTLRegionMake2D(0, 0, w, h);
  [t replaceRegion:all mipmapLevel:level slice:slice withBytes:z.bytes bytesPerRow:w * 4 + pad bytesPerImage:0];
  [s replaceRegion:all mipmapLevel:level slice:slice withBytes:b.bytes bytesPerRow:w + pad bytesPerImage:0];
}
static BOOL has(id<MTLTexture> t, id<MTLTexture> s, NSUInteger level, NSUInteger slice, MTLRegion r, NSUInteger k) {
  const NSUInteger w = r.size.width, h = r.size.height, pad = 12;
  NSMutableData *z = [NSMutableData dataWithLength:(w * 4 + pad) * h], *b = [NSMutableData dataWithLength:(w + pad) * h];
  memset(z.mutableBytes, 0xee, z.length);
  memset(b.mutableBytes, 0xee, b.length);
  [t getBytes:z.mutableBytes bytesPerRow:w * 4 + pad bytesPerImage:0 fromRegion:r mipmapLevel:level slice:slice];
  [s getBytes:b.mutableBytes bytesPerRow:w + pad bytesPerImage:0 fromRegion:r mipmapLevel:level slice:slice];
  const uint8_t *zp = z.bytes, *bp = b.bytes;
  for (NSUInteger y = 0; y < h; ++y, zp += w * 4 + pad, bp += w + pad) {
    for (NSUInteger x = 0; x < w; ++x) {
      const float v = depth_at(r.origin.x + x, r.origin.y + y, k);
      if (memcmp(zp + x * 4, &v, 4) || bp[x] != stencil_at(r.origin.x + x, r.origin.y + y, k)) return NO;
    }
    for (NSUInteger i = 0; i < pad; ++i) if (zp[w * 4 + i] != 0xee || bp[w + i] != 0xee) return NO;
  }
  return YES;
}
typedef void (^Enc)(id<MTLBlitCommandEncoder> e);
static NSString *run(id<MTLCommandQueue> q, Enc enc) {
  id<MTLCommandBuffer> c = [q commandBuffer];
  id<MTLBlitCommandEncoder> e = [c blitCommandEncoder];
  enc(e);
  [e endEncoding];
  [c commit];
  [c waitUntilCompleted];
  return c.error.localizedDescription ?: @"";
}
@protocol Uses
- (BOOL)readsDepth;
- (BOOL)writesDepth;
- (BOOL)readsStencil;
- (BOOL)writesStencil;
@end
// OpenGL asks these of every depth stencil state. Each kind of state gets the answers of Apple's driver.
static void uses(id<MTLDevice> dev, id<MTLDevice> apple) {
  int different = 0;
  for (NSUInteger i = 0; i < 8 * 2 * 8 * 27 * 4 * 3; ++i) {
    NSUInteger n = i;
#define PICK(count) ({ NSUInteger v = n % (count); n /= (count); v; })
    MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
    MTLStencilDescriptor *s = [MTLStencilDescriptor new];
    d.depthCompareFunction = PICK(8);
    d.depthWriteEnabled = PICK(2);
    s.stencilCompareFunction = PICK(8);
    s.stencilFailureOperation = PICK(3);
    s.depthFailureOperation = PICK(3);
    s.depthStencilPassOperation = PICK(3);
    s.readMask = PICK(2) ? 0xff : 0;
    s.writeMask = PICK(2) ? 0xff : 0;
    const NSUInteger faces = PICK(3);
    if (faces != 1) d.frontFaceStencil = s;
    if (faces != 0) d.backFaceStencil = s;
    id<Uses> a = (id)[dev newDepthStencilStateWithDescriptor:d], b = (id)[apple newDepthStencilStateWithDescriptor:d];
    // Apple's driver answers an Intel app with a bit other than 1.
    different += !a.readsDepth != !b.readsDepth || !a.writesDepth != !b.writesDepth ||
                 !a.readsStencil != !b.readsStencil || !a.writesStencil != !b.writesStencil;
  }
  CHECK(!different, "depth stencil states say what they read and write (%d differ)", different);
  BOOL same = YES;
  for (NSUInteger mode = 0; mode < 3; ++mode)
    same &= [dev newBufferWithLength:4096 options:mode << MTLResourceStorageModeShift].storageMode == mode;
  CHECK(same, "a buffer has the storage mode it was made with");
}
int main(int argc, char **argv) { setbuf(stdout, NULL); @autoreleasepool {
  if (argc < 2 || !dlopen(argv[1], RTLD_NOW)) { printf("dlopen failed: %s\n", dlerror()); return 2; }
  id dev = (__bridge id)CFBridgingRetain(class_createInstance(objc_getClass(PECTIN_DEVICE_CLASS), 0));
  id<MTLDevice> apple = MTLCreateSystemDefaultDevice();
  if (apple) uses(dev, apple);
  const MTLPixelFormat both = MTLPixelFormatDepth32Float_Stencil8, only = MTLPixelFormatX32_Stencil8;
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:both width:5 height:3 mipmapped:NO];
  id<MTLTexture> t = [dev newTextureWithDescriptor:td], s = [t newTextureViewWithPixelFormat:only];
  put(t, s, 0, 0, 0);
  // 5 x 3 samples are inside the first 8 x 8 of the stencil, which follows three rows of depth.
  const uint8_t *p = memory(t);
  const NSUInteger row = t.bufferBytesPerRow / 2;
  BOOL z = YES, b = YES;
  for (NSUInteger y = 0; y < 3; ++y)
    for (NSUInteger x = 0; x < 5; ++x) {
      const float v = depth_at(x, y, 0);
      z &= !memcmp(p + y * row + x * 4, &v, 4);
      b &= p[3 * row + y * 8 + x] == stencil_at(x, y, 0);
    }
  CHECK(z, "replaceRegion of the texture writes rows of depth");
  CHECK(b, "replaceRegion of its stencil view writes UIF stencil");

  td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:both width:W height:H mipmapped:YES];
  td.textureType = MTLTextureType2DArray;
  td.arrayLength = Slices;
  td.mipmapLevelCount = Levels;
  id<MTLTexture> a = [dev newTextureWithDescriptor:td], as = [a newTextureViewWithPixelFormat:only];
  for (NSUInteger l = 0; l < Levels; ++l) for (NSUInteger i = 0; i < Slices; ++i) put(a, as, l, i, l * Slices + i);
  for (NSUInteger l = 0; l < Levels; ++l) for (NSUInteger i = 0; i < Slices; ++i) {
    const NSUInteger w = W >> l, h = H >> l;
    CHECK(has(a, as, l, i, MTLRegionMake2D(0, 0, w, h), l * Slices + i), "level %lu slice %lu", (unsigned long)l, (unsigned long)i);
    CHECK(has(a, as, l, i, MTLRegionMake2D(3, 5, w - 7, h - 6), l * Slices + i), "level %lu slice %lu, a region", (unsigned long)l, (unsigned long)i);
  }
  id<MTLTexture> v = [a newTextureViewWithPixelFormat:both textureType:MTLTextureType2D levels:NSMakeRange(1, 1) slices:NSMakeRange(1, 1)];
  CHECK(has(v, [v newTextureViewWithPixelFormat:only], 0, 0, MTLRegionMake2D(1, 1, 20, 20), 3), "a view of level 1 slice 1");

  // Without V3D, a copy that passes the checks fails in its shader. Tight buffers show the size of a pixel.
  id<MTLCommandQueue> q = [dev newCommandQueue];
  const MTLOrigin o = MTLOriginMake(0, 0, 0);
  const MTLSize sz = MTLSizeMake(5, 3, 1);
  const struct { const char *name; id<MTLTexture> t; MTLBlitOption option; NSUInteger bytes; } c[] = {
    { "no option", t, MTLBlitOptionNone, 4 }, { "depth option", t, MTLBlitOptionDepthFromDepthStencil, 4 },
    { "stencil option", t, MTLBlitOptionStencilFromDepthStencil, 1 }, { "stencil view", s, MTLBlitOptionNone, 1 } };
  for (int i = 0; i < 4; ++i) for (int small = 0; small < 2; ++small) {
    const NSUInteger pitch = 5 * c[i].bytes;
    id<MTLTexture> x = c[i].t;
    const MTLBlitOption option = c[i].option;
    id<MTLBuffer> m = [dev newBufferWithLength:3 * pitch - (NSUInteger)small options:0];
    NSString *out = run(q, ^(id<MTLBlitCommandEncoder> e) {
      [e copyFromTexture:x sourceSlice:0 sourceLevel:0 sourceOrigin:o sourceSize:sz toBuffer:m destinationOffset:0
          destinationBytesPerRow:pitch destinationBytesPerImage:3 * pitch options:option]; });
    NSString *in = run(q, ^(id<MTLBlitCommandEncoder> e) {
      [e copyFromBuffer:m sourceOffset:0 sourceBytesPerRow:pitch sourceBytesPerImage:3 * pitch sourceSize:sz toTexture:x
          destinationSlice:0 destinationLevel:0 destinationOrigin:o options:option]; });
    CHECK(out.length && [out containsString:@"outside"] == small, "%s, to a buffer: %s", c[i].name, out.UTF8String);
    CHECK(in.length && [in containsString:@"outside"] == small, "%s, from a buffer: %s", c[i].name, in.UTF8String);
  }
  td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float width:5 height:3 mipmapped:NO];
  id<MTLTexture> d = [dev newTextureWithDescriptor:td];
  NSString *why = run(q, ^(id<MTLBlitCommandEncoder> e) {
    [e copyFromTexture:s sourceSlice:0 sourceLevel:0 sourceOrigin:o sourceSize:sz toTexture:d destinationSlice:0
        destinationLevel:0 destinationOrigin:o]; });
  CHECK([why containsString:@"only copied to another one"], "stencil view to Depth32Float: %s", why.UTF8String);
  id<MTLTexture> t2 = [dev newTextureWithDescriptor:({ td.pixelFormat = both; td; })];
  why = run(q, ^(id<MTLBlitCommandEncoder> e) {
    [e copyFromTexture:t2 sourceSlice:0 sourceLevel:0 sourceOrigin:o sourceSize:sz toTexture:s destinationSlice:0
        destinationLevel:0 destinationOrigin:o]; });
  CHECK(why.length && ![why containsString:@"pixel formats"], "texture to the stencil view of another: %s", why.UTF8String);
  CHECK(has(t, s, 0, 0, MTLRegionMake2D(0, 0, 5, 3), 0), "nothing copied");
  printf("%s\n", fails ? "FAILED" : "PASSED");
  return fails ? 1 : 0;
}}
