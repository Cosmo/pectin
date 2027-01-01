#pragma once
/* What the light of each kind of lamp looks like to a sensor, and how to get natural colors from it.
 *
 * Measured by Raspberry Pi. Modified from ov5647.json and imx219.json in libcamera 0.0.4
 * (src/ipa/raspberrypi/data), converted to integers.
 * Copyright (c) 2019-2020 Raspberry Pi Ltd
 * BSD-2-Clause, see third_party/licenses/libcamera.txt. */

#include <stdint.h>

#include "cam_rp1_regs.hpp"

namespace pectin::cam {

/* Colors are relative to green. 4096 is 1. */
struct White { uint16_t kelvin, red, blue; };
/* From the sensor's colors to sRGB, 1024 is 1. */
struct ColorMatrix { uint16_t kelvin; int16_t value[9]; };

struct Tuning {
    const char *sensor;
    uint32_t black;         /* the value of black, of 65536 */
    uint32_t brightness;    /* the mean that the exposure aims for, of 65536 */
    uint32_t whites, matrices;
    White white[7];         /* gray under light of rising color temperature */
    ColorMatrix matrix[8];
};

inline constexpr Tuning kOv5647Tuning = {
    "OV5647", 1024u, 13107u, 7u, 8u,
    {{2500u, 4214u, 1844u}, {2803u, 3862u, 2092u}, {2914u, 3853u, 2100u}, {3605u, 3384u, 2560u}, {4540u, 3003u, 3086u}, {5699u, 2750u, 3534u}, {8625u, 2491u, 4101u}},
    {
        {2500u, {1748, -54, -670, -643, 1729, -62, -46, -1921, 2991}},
        {2803u, {1786, -192, -570, -578, 1718, -116, -16, -1645, 2684}},
        {2912u, {1794, -228, -543, -559, 1674, -92, 27, -1608, 2605}},
        {2914u, {1766, -296, -445, -565, 1668, -79, 20, -1317, 2321}},
        {3605u, {1847, -447, -376, -476, 1606, -106, 10, -1028, 2043}},
        {4540u, {1897, -477, -396, -452, 1725, -249, 42, -877, 1858}},
        {5699u, {2034, -651, -359, -355, 1578, -200, 4, -726, 1746}},
        {8625u, {2270, -580, -665, -421, 2013, -568, -24, -855, 1903}},
    },
};

inline constexpr Tuning kImx219Tuning = {
    "IMX219", 4096u, 10486u, 7u, 8u,
    {{2498u, 3813u, 1474u}, {2911u, 3556u, 1754u}, {2919u, 3423u, 1893u}, {3627u, 3132u, 2182u}, {4600u, 2490u, 2753u}, {5716u, 2340u, 2874u}, {8575u, 1774u, 3292u}},
    {
        {2498u, {1625, -184, -417, -621, 2083, -438, -201, -1733, 2957}},
        {2811u, {1655, -340, -291, -564, 2025, -438, -123, -1463, 2610}},
        {2911u, {1667, -423, -220, -594, 2091, -473, -78, -1161, 2263}},
        {2919u, {1666, -386, -255, -538, 1999, -437, -111, -1382, 2517}},
        {3627u, {1745, -586, -135, -489, 1905, -392, -76, -847, 1947}},
        {4600u, {1725, -626, -76, -429, 2089, -636, -88, -693, 1805}},
        {5716u, {1848, -755, -69, -369, 1877, -484, -86, -578, 1687}},
        {8575u, {1939, -783, -132, -281, 2208, -903, -123, -699, 1846}},
    },
};

/* The brightness curve, the same for both sensors: input and output of 65536 */
struct GammaPoint { uint32_t in, out; };
inline constexpr GammaPoint kGammaCurve[] = {
    {0u, 0u}, {1024u, 5040u}, {2048u, 9338u}, {3072u, 12356u}, {4096u, 15312u}, {5120u, 18051u},
    {6144u, 20790u}, {7168u, 23193u}, {8192u, 25744u}, {9216u, 27942u}, {10240u, 30035u}, {11264u, 32005u},
    {12288u, 33975u}, {13312u, 35815u}, {14336u, 37600u}, {15360u, 39168u}, {16384u, 40642u}, {18432u, 43379u},
    {20480u, 45749u}, {22528u, 47753u}, {24576u, 49621u}, {26624u, 51253u}, {28672u, 52698u}, {30720u, 53796u},
    {32768u, 54876u}, {36864u, 57012u}, {40960u, 58656u}, {45056u, 59954u}, {49152u, 61183u}, {53248u, 62355u},
    {57344u, 63419u}, {61440u, 64476u}, {65535u, 65535u},
};

/* As the camera processor wants it: 64 points, closer together where it is dark, each with the
 * step to the next one in the upper half. */
struct GammaTable { uint32_t point[64]; };
consteval GammaTable gamma_table() {
    const auto at = [](uint32_t in) -> uint32_t {
        uint32_t i = 1u;
        while (kGammaCurve[i].in < in && i + 1u < sizeof kGammaCurve / sizeof kGammaCurve[0]) ++i;
        const GammaPoint a = kGammaCurve[i - 1u], b = kGammaCurve[i];
        if (in >= b.in) return b.out;
        return a.out + (b.out - a.out) * (in - a.in) / (b.in - a.in);
    };
    const auto input = [](uint32_t n) -> uint32_t {
        return n < 32u ? n * 512u : n < 48u ? 16384u + (n - 32u) * 1024u : 32768u + (n - 48u) * 2048u;
    };
    GammaTable table{};
    for (uint32_t n = 0; n < 64u; ++n) table.point[n] = (at(input(n + 1u)) - at(input(n))) << 16 | at(input(n));
    return table;
}
inline constexpr GammaTable kGamma = gamma_table();

/* Null for sensors without a video mode. */
inline constexpr const Tuning *tuning_of(SensorId id) noexcept {
    return id == SensorId::Ov5647 ? &kOv5647Tuning : id == SensorId::Imx219 ? &kImx219Tuning : nullptr;
}

}  // namespace pectin::cam
