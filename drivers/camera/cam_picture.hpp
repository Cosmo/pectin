#pragma once
/* Watches the raw pictures of a camera sensor and keeps their brightness and white balance right.
 * The camera processor turns them into video (drivers/video/isp.cpp). Integer arithmetic only,
 * because the kernel leaves the FP registers to programs. Has no kernel dependencies, for the
 * host tests. */

#include <stddef.h>
#include <stdint.h>

#include "cam_tuning.hpp"

namespace pectin::cam {

/* The mean colors of one part of the picture, without what is overexposed. Black is 0. */
struct Zone { uint32_t red, green, blue; };

struct Measurement {
    static constexpr uint32_t kColumns = 16u, kRows = 9u;
    Zone zone[kRows][kColumns];
    Zone all;               /* everything, overexposed or not */
};

/* bytes holds RGGB with 16 bits for each pixel. Looks at 50 groups of 2x2 pixels in each zone. It
 * reads eight bytes at a time, because the sensor's memory is uncached and every read is slow. */
inline bool measure(const uint8_t *bytes, uint32_t stride, uint32_t width, uint32_t height, uint32_t black,
                    Measurement &out) noexcept {
    constexpr uint32_t steps = 5u, overexposed = 64000u;
    const uint32_t zone_width = width / Measurement::kColumns, zone_height = height / Measurement::kRows;
    const uint32_t step_x = zone_width / steps & ~3u, step_y = zone_height / steps & ~1u;
    if (!bytes || stride % 8u || stride < width * 2u || !step_x || !step_y) return false;
    const auto four = [](const uint8_t *at) noexcept { return *reinterpret_cast<const volatile uint64_t *>(at); };
    uint64_t total[3] = {};
    for (uint32_t zone_y = 0; zone_y < Measurement::kRows; ++zone_y) {
        for (uint32_t zone_x = 0; zone_x < Measurement::kColumns; ++zone_x) {
            uint32_t sum[3] = {}, used = 0u;
            for (uint32_t i = 0; i < steps * steps; ++i) {
                const uint32_t y = zone_y * zone_height + i / steps * step_y;
                const uint32_t x = (zone_x * zone_width & ~3u) + i % steps * step_x;
                const uint8_t *line = bytes + y * stride + x * 2u;
                const uint64_t upper = four(line), lower = four(line + stride);
                for (uint32_t shift = 0; shift < 64u; shift += 32u) {
                    const uint32_t value[3] = {static_cast<uint16_t>(upper >> shift),
                        (static_cast<uint32_t>(static_cast<uint16_t>(upper >> (shift + 16u))) + static_cast<uint16_t>(lower >> shift)) / 2u,
                        static_cast<uint16_t>(lower >> (shift + 16u))};
                    const bool usable = value[0] < overexposed && value[1] < overexposed && value[2] < overexposed;
                    used += usable;
                    for (uint32_t c = 0; c < 3u; ++c) {
                        const uint32_t light = value[c] > black ? value[c] - black : 0u;
                        total[c] += light;
                        if (usable) sum[c] += light;
                    }
                }
            }
            Zone &zone = out.zone[zone_y][zone_x];
            zone = {};
            if (used >= steps * steps) zone = {sum[0] / used, sum[1] / used, sum[2] / used};
        }
    }
    constexpr uint64_t groups = Measurement::kColumns * Measurement::kRows * steps * steps * 2u;
    out.all = {static_cast<uint32_t>(total[0] / groups), static_cast<uint32_t>(total[1] / groups),
               static_cast<uint32_t>(total[2] / groups)};
    return true;
}

/* What the camera processor needs for one picture. 1024 is 1. */
struct Colors {
    uint32_t red, green, blue;
    int32_t matrix[9];
};

/* Finds the color temperature of the light. Under the right one, many zones are gray. Those that
 * are far from gray all count the same, so a large colored area doesn't pull the result over.
 * This idea and the limit come from libcamera (awb.cpp). */
struct WhiteBalance {
    static constexpr uint32_t kFirst = 2500u, kLast = 8500u, kStep = 100u;
    static constexpr uint32_t kDark = 256u;             /* a darker zone says little about its color */
    static constexpr uint32_t kEnough = 10u;            /* zones */
    static constexpr int64_t kFar = (1 << 24) / 5;      /* 0.2, for the square of a distance */

    uint32_t kelvin;        /* 0 until the first measurement */
    uint32_t distance;      /* mean of the best temperature, 1 << 24 is 1 */

    static White white_at(const Tuning &tuning, uint32_t kelvin) noexcept {
        const White *w = tuning.white;
        if (kelvin <= w[0].kelvin) return w[0];
        if (kelvin >= w[tuning.whites - 1u].kelvin) return w[tuning.whites - 1u];
        while (w[1].kelvin < kelvin) ++w;
        return {static_cast<uint16_t>(kelvin), static_cast<uint16_t>(between(w[0].red, w[1].red, w[0].kelvin, w[1].kelvin, kelvin)),
                static_cast<uint16_t>(between(w[0].blue, w[1].blue, w[0].kelvin, w[1].kelvin, kelvin))};
    }
    static int32_t between(int32_t a, int32_t b, uint32_t from, uint32_t to, uint32_t at) noexcept {
        return a + (b - a) * static_cast<int32_t>(at - from) / static_cast<int32_t>(to - from);
    }

    void update(const Tuning &tuning, const Measurement &measured) noexcept {
        uint32_t red[Measurement::kRows * Measurement::kColumns], blue[Measurement::kRows * Measurement::kColumns], zones = 0u;
        for (const auto &row : measured.zone) {
            for (const Zone &zone : row) {
                if (zone.green < kDark) continue;
                red[zones] = zone.red * 4096u / zone.green;
                blue[zones++] = zone.blue * 4096u / zone.green;
            }
        }
        if (zones < kEnough) return;
        uint32_t best = 0u;
        int64_t least = 0;
        for (uint32_t at = kFirst; at <= kLast; at += kStep) {
            const White white = white_at(tuning, at);
            int64_t sum = 0;
            for (uint32_t i = 0; i < zones; ++i) {
                const int64_t r = static_cast<int64_t>(red[i]) * 4096 / white.red - 4096;
                const int64_t b = static_cast<int64_t>(blue[i]) * 4096 / white.blue - 4096;
                const int64_t far = r * r + b * b;
                sum += far < kFar ? far : kFar;
            }
            if (!best || sum < least) {
                best = at;
                least = sum;
            }
        }
        distance = static_cast<uint32_t>(least / zones);
        /* Follows slowly, so that somebody walking by doesn't change all colors. */
        kelvin = kelvin ? (kelvin * 7u + best) / 8u : best;
    }

    Colors colors(const Tuning &tuning) const noexcept {
        constexpr uint32_t daylight = 5000u;
        const uint32_t at = kelvin ? kelvin : daylight;
        const White white = white_at(tuning, at);
        /* White stays white where the sensor is full, although black takes a part of its range. */
        const uint32_t full = 1024u * 65536u / (65536u - tuning.black);
        uint32_t gain[3] = {full * 4096u / white.red, full, full * 4096u / white.blue};
        const uint32_t least = gain[0] < gain[2] ? gain[0] : gain[2];
        if (least < full) for (auto &g : gain) g = g * full / least;
        Colors out{gain[0], gain[1], gain[2], {}};
        const ColorMatrix *m = tuning.matrix, *last = m + tuning.matrices - 1u;
        while (m + 1 < last && m[1].kelvin < at) ++m;
        const uint32_t within = at < m[0].kelvin ? m[0].kelvin : at > m[1].kelvin ? m[1].kelvin : at;
        for (uint32_t i = 0; i < 9u; ++i) out.matrix[i] = between(m[0].value[i], m[1].value[i], m[0].kelvin, m[1].kelvin, within);
        return out;
    }
};

/* Aims for a mean brightness, first with the time of the exposure and then with the gain. */
struct Exposure {
    static constexpr uint32_t kShortest = 10u, kMostGain = 2048u;   /* lines and 8.0 */

    uint32_t lines, gain_x256;

    void reset(uint16_t frame_lines) noexcept {
        lines = frame_lines / 2u;
        gain_x256 = 256u;
    }
    static uint32_t brightness(const Zone &light, const Colors &colors) noexcept {
        /* BT.601 of the balanced colors */
        const uint64_t sum = 77ull * light.red * colors.red + 150ull * light.green * colors.green + 29ull * light.blue * colors.blue;
        return static_cast<uint32_t>(sum >> 18);
    }
    /* True if something changed. */
    bool update(uint32_t now, uint32_t wanted, uint16_t frame_lines) noexcept {
        if (now >= wanted - wanted / 10u && now <= wanted + wanted / 10u) return false;
        const uint32_t longest = imx219_clamp_exposure(frame_lines, frame_lines);
        const uint32_t old_lines = lines, old_gain = gain_x256;
        const uint64_t light = static_cast<uint64_t>(lines) * gain_x256;
        /* Half of the way, and never far at once, because the sensor follows two pictures later. */
        uint64_t next = light * wanted / (now ? now : 1u);
        if (next < light * 7u / 10u) next = light * 7u / 10u;
        if (next > light * 15u / 10u) next = light * 15u / 10u;
        next = (light + next) / 2u;
        if (next <= longest * 256u) {
            lines = static_cast<uint32_t>(next / 256u);
            if (lines < kShortest) lines = kShortest;
            gain_x256 = 256u;
        } else {
            lines = longest;
            const uint64_t gain = next / longest;
            gain_x256 = gain < kMostGain ? static_cast<uint32_t>(gain) : kMostGain;
        }
        return lines != old_lines || gain_x256 != old_gain;
    }
};

}  // namespace pectin::cam
