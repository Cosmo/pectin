#pragma once
#include "isp_tiles.hpp"
// The camera processor (PiSP Back End). It converts decoded video from SAND columns
// to two linear planes, and develops what a camera sensor sends. Knows its registers
// and its interrupt, but not who may use it or what is mapped. hevc_engine.cpp sees
// to that, one call at a time.
namespace pectin::hevc::isp {
struct Job {
    Picture picture;
    uint64_t input[2], output[2];       // luma and chroma, in the decoder's address space
    uint64_t tiles;                     // from split()
    uint32_t count;
};
// Turns the values of a sensor into natural colors.
struct Look {
    uint32_t order;                     // of the colors in a group of 2x2 pixels: 0 RGGB, 1 GBRG, 2 BGGR, 3 GRBG
    uint32_t black;                     // value of black, of 65536
    uint32_t red, green, blue;          // white balance, 1024 is 1
    int32_t matrix[9];                  // from the sensor's colors to sRGB, 1024 is 1
    const uint32_t *gamma;              // 64 points, each with the step to the next one in the high half
};
struct RawJob {
    Raw picture;
    uint64_t input, output;
    uint64_t tiles;                     // from split()
    uint32_t count;
    Look look;
};
[[nodiscard]] bool untouched() noexcept;    // idle, and nobody has used it since power-up
[[nodiscard]] bool start() noexcept;        // once, with its clock on
// Sleeps until the picture is written. False is final: it may still be writing.
[[nodiscard]] bool run(const Job &,uint32_t &us) noexcept;
[[nodiscard]] bool run(const RawJob &,uint32_t &us) noexcept;
}
