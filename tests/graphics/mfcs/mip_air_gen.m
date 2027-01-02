// mip_air_gen <file.metal> <out.h> [<kernel> <PREFIX>]: the AIR of a Metal plug-in built-in kernel as
// Apple's Metal front end produces it (-[MTLFunction bitcodeData]; the OS compiler, no Metal
// Toolchain needed), written as a C array; mfcs translates it on V3D like any application kernel.
//   graphics/compiler/mfcs_mip.metal -> graphics/compiler/mfcs_mip_air.h (default: pectin_generate_mip, MFCS_MIP / kMfcsMipAir)
//   graphics/compiler/mfcs_mip.metal -> graphics/compiler/mfcs_mip3d_air.h pectin_generate_mip3d MFCS_MIP3D (kMfcsMip3DAir; 3D textures)
//   graphics/compiler/mfcs_fill_buffer.metal -> graphics/compiler/mfcs_fill_buffer_air.h pectin_fill_buffer MFCS_FILL (kMfcsFillAir)
//   graphics/compiler/mfcs_copy_bytes.metal -> graphics/compiler/mfcs_copy_bytes_air.h pectin_copy_bytes MFCS_COPY (kMfcsCopyAir)
//   graphics/compiler/mfcs_blocks.metal -> graphics/compiler/mfcs_copy_blocks_air.h pectin_copy_blocks MFCS_COPY_BLOCKS (kMfcsCopyBlocksAir)
//   graphics/compiler/mfcs_blocks.metal -> graphics/compiler/mfcs_fill_blocks_air.h pectin_fill_blocks MFCS_FILL_BLOCKS (kMfcsFillBlocksAir)
//   graphics/compiler/mfcs_decode_bc.metal -> graphics/compiler/mfcs_decode_bc_air.h pectin_decode_bc MFCS_DECODE (kMfcsDecodeAir)
//   graphics/compiler/mfcs_texels.metal -> graphics/compiler/mfcs_texels_air.h pectin_texels MFCS_TEXELS (kMfcsTexelsAir)
//   graphics/compiler/mfcs_texels.metal -> graphics/compiler/mfcs_pvrtc_air.h pectin_decode_pvrtc MFCS_PVRTC (kMfcsPvrtcAir)
//   graphics/compiler/mfcs_resolve.metal -> graphics/compiler/mfcs_resolve_air.h pectin_resolve MFCS_RESOLVE (kMfcsResolveAir)
//   graphics/compiler/mfcs_conv2d.metal -> graphics/compiler/mfcs_conv2d_air.h pectin_conv2d MFCS_CONV2D (kMfcsConv2DAir)
//   graphics/compiler/mfcs_conv2d.metal -> graphics/compiler/mfcs_conv2d_weights_air.h pectin_conv2d_weights MFCS_CONV2D_WEIGHTS (kMfcsConv2DWeightsAir)
//   graphics/compiler/mfcs_conv2d.metal -> graphics/compiler/mfcs_conv2d_source_air.h pectin_conv2d_source MFCS_CONV2D_SOURCE (kMfcsConv2DSourceAir)
//   graphics/compiler/mfcs_depthwise.metal -> graphics/compiler/mfcs_depthwise_air.h pectin_depthwise MFCS_DEPTHWISE (kMfcsDepthwiseAir)
//   graphics/compiler/mfcs_depthwise.metal -> graphics/compiler/mfcs_depthwise_fours_air.h pectin_depthwise_fours MFCS_DEPTHWISE_FOURS (kMfcsDepthwiseFoursAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_air.h pectin_matmul MFCS_MATMUL (kMfcsMatmulAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_pack_air.h pectin_matmul_pack MFCS_MATMUL_PACK (kMfcsMatmulPackAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_half_air.h pectin_matmul_half MFCS_MATMUL_HALF (kMfcsMatmulHalfAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_pack_half_air.h pectin_matmul_pack_half MFCS_MATMUL_PACK_HALF (kMfcsMatmulPackHalfAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_pad_air.h pectin_matmul_pad MFCS_MATMUL_PAD (kMfcsMatmulPadAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_pad_half_air.h pectin_matmul_pad_half MFCS_MATMUL_PAD_HALF (kMfcsMatmulPadHalfAir)
//   graphics/compiler/mfcs_matmul.metal -> graphics/compiler/mfcs_matmul_padded_half_air.h pectin_matmul_padded_half MFCS_MATMUL_PADDED_HALF (kMfcsMatmulPaddedHalfAir)
//   graphics/compiler/mfcs_filter.metal -> graphics/compiler/mfcs_filter_across_air.h pectin_filter_across MFCS_FILTER_ACROSS (kMfcsFilterAcrossAir)
//   graphics/compiler/mfcs_filter.metal -> graphics/compiler/mfcs_filter_down_air.h pectin_filter_down MFCS_FILTER_DOWN (kMfcsFilterDownAir)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
int main(int argc, char **argv) { @autoreleasepool {
  if (argc != 3 && argc != 5) { fprintf(stderr, "usage: mip_air_gen <file.metal> <out.h> [<kernel> <PREFIX>]\n"); return 2; }
  NSString *kernel = argc == 5 ? @(argv[3]) : @"pectin_generate_mip", *prefix = argc == 5 ? @(argv[4]) : @"MFCS_MIP";
  NSString *src0 = [@(argv[1]) lastPathComponent], *hdr = [@(argv[2]) lastPathComponent];
  NSString *guard = [[[hdr uppercaseString] stringByReplacingOccurrencesOfString:@"." withString:@"_"] stringByReplacingOccurrencesOfString:@"-" withString:@"_"];
  // kMfcsMipAir from MFCS_MIP: k + camel case of the words after the first
  NSMutableString *arr = [NSMutableString stringWithString:@"k"];
  for (NSString *w in [[prefix lowercaseString] componentsSeparatedByString:@"_"]) [arr appendString:w.capitalizedString];
  [arr appendString:@"Air"];
  NSError *e = nil;
  NSString *src = [NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:&e];
  // the compiler has no include path here
  for (NSRange at; (at = [src rangeOfString:@"#include \""]).length;) {
    NSRange line = [src lineRangeForRange:at];
    NSString *name = [[src substringWithRange:line] componentsSeparatedByString:@"\""][1];
    NSString *path = [[@(argv[1]) stringByDeletingLastPathComponent] stringByAppendingPathComponent:name];
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:&e];
    src = text ? [src stringByReplacingCharactersInRange:line withString:text] : nil;
  }
  id<MTLDevice> d = MTLCreateSystemDefaultDevice();
  id<MTLLibrary> lib = src ? [d newLibraryWithSource:src options:nil error:&e] : nil;
  id<MTLFunction> f = [lib newFunctionWithName:kernel];
  dispatch_data_t bc = f ? (dispatch_data_t)[(id)f performSelector:NSSelectorFromString(@"bitcodeData")] : nil;
  if (!bc) { fprintf(stderr, "mip_air_gen: %s\n", e ? e.description.UTF8String : "no bitcode"); return 1; }
  NSData *data = (NSData *)bc;
  NSString *what = [kernel isEqual:@"pectin_generate_mip"] ? @"-[MTLBlitCommandEncoder generateMipmapsForTexture:]"
                  : [kernel isEqual:@"pectin_generate_mip3d"] ? @"-[MTLBlitCommandEncoder generateMipmapsForTexture:] on 3D textures"
                  : [kernel isEqual:@"pectin_fill_buffer"] ? @"-[MTLBlitCommandEncoder fillBuffer:range:value:]"
                  : [kernel isEqual:@"pectin_copy_bytes"] ? @"the MTLBlitCommandEncoder buffer and texture copies"
                  : [kernel isEqual:@"pectin_copy_blocks"] || [kernel isEqual:@"pectin_fill_blocks"] ? @"the fast part of the blit copies and fills"
                  : [kernel isEqual:@"pectin_decode_bc"] ? @"BC6H and BC7 blocks to texels"
                  : [kernel isEqual:@"pectin_texels"] ? @"ETC and ASTC blocks to texels"
                  : [kernel isEqual:@"pectin_decode_pvrtc"] ? @"PVRTC blocks to texels"
                  : [kernel isEqual:@"pectin_conv2d"] ? @"MetalPerformanceShaders' 2D convolution"
                  : [kernel isEqual:@"pectin_conv2d_weights"] ? @"the weights of pectin_conv2d in the order it reads them"
                  : [kernel isEqual:@"pectin_conv2d_source"] ? @"the source of pectin_conv2d in the order it reads it"
                  : [kernel isEqual:@"pectin_depthwise"] ? @"MetalPerformanceShaders' depthwise convolution"
                  : [kernel isEqual:@"pectin_depthwise_fours"] ? @"MetalPerformanceShaders' depthwise convolution, four channels at once"
                  : [kernel isEqual:@"pectin_matmul"] ? @"MetalPerformanceShaders' matrix product"
                  : [kernel isEqual:@"pectin_matmul_pack"] ? @"a factor of pectin_matmul in the order it reads it"
                  : [kernel isEqual:@"pectin_matmul_half"] ? @"MetalPerformanceShaders' matrix product of 16-bit floats"
                  : [kernel isEqual:@"pectin_matmul_pack_half"] ? @"a factor of pectin_matmul_half in the order it reads it"
                  : [kernel isEqual:@"pectin_matmul_pad"] || [kernel isEqual:@"pectin_matmul_pad_half"] ? @"a factor of pectin_matmul with full rows"
                  : [kernel isEqual:@"pectin_matmul_padded_half"] ? @"pectin_matmul_half after pectin_matmul_pad_half"
                  : [kernel isEqual:@"pectin_filter_across"] || [kernel isEqual:@"pectin_filter_down"] ? @"MetalPerformanceShaders' wide separable filters" : @"built-in";
  NSMutableString *h = [NSMutableString stringWithFormat:
    @"/* %@ - generated by tests/graphics/mfcs/mip_air_gen.m from %@; do not edit.\n"
     " * AIR of kernel %@ (%@). */\n"
     "#ifndef %@\n#define %@\n#define %@_KERNEL \"%@\"\n"
     "static const unsigned char %@[] __attribute__((aligned(4))) = {", hdr, src0, kernel, what, guard, guard, prefix, kernel, arr];
  const uint8_t *p = data.bytes;
  for (NSUInteger i = 0; i < data.length; ++i) [h appendFormat:@"%s0x%02x,", i % 16 ? " " : "\n  ", p[i]];
  [h appendString:@"\n};\n#endif\n"];
  if (![h writeToFile:@(argv[2]) atomically:YES encoding:NSUTF8StringEncoding error:&e]) { fprintf(stderr, "mip_air_gen: %s\n", e.description.UTF8String); return 1; }
  printf("mip_air_gen: %lu bytes of AIR -> %s\n", (unsigned long)data.length, argv[2]);
  return 0;
}}
