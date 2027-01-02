#include <metal_stdlib>
using namespace metal;
// The fast part of the Metal plug-in's blit copies and fills: 16 bytes per thread, so that the 16 lanes of a V3D
// thread read and write whole cache lines. On a Pi 5 a copy runs at 6.3 GB/s and a fill at 14.2 GB/s, and with a
// 4-byte word per thread at 1.9 and 4.8. mfcs_copy_bytes.metal and mfcs_fill_buffer.metal do what is left: the
// bytes at the ends, and rows that don't start at a multiple of 16.
// AIR: tests/graphics/mfcs/mip_air_gen.m -> mfcs_copy_blocks_air.h, mfcs_fill_blocks_air.h.
kernel void pectin_copy_blocks(device uint4 *dst [[buffer(0)]],
                               device const uint4 *src [[buffer(1)]],
                               constant uint2 &pitch [[buffer(2)]],    // blocks from one row to the next
                               uint2 at [[thread_position_in_grid]]) {
    dst[at.y * pitch.x + at.x] = src[at.y * pitch.y + at.x];
}

kernel void pectin_fill_blocks(device uint4 *dst [[buffer(0)]],
                               constant uint &value [[buffer(1)]],     // the byte, four times
                               uint i [[thread_position_in_grid]]) {
    dst[i] = uint4(value);
}
