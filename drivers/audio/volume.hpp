// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

// See Project Malum: https://github.com/Cam396/ProjectMalum/commit/b65450c
namespace pectin::volume {

// The slider has steps of 0.5 dB, from -63.5 to 0 dB. The lowest one is silent, as on other Mac outputs.
inline constexpr int32_t kMaxLevel = 127;
inline constexpr int32_t kMinDecibels = -(kMaxLevel << 16) / 2; // IOFixed

// Gains are fractions of 65536.
inline constexpr uint32_t kUnity = 1u << 16;
// A change from silent to full takes 256 frames, about 5 ms at 48 kHz, so it does not click.
inline constexpr uint32_t kRampStep = kUnity / 256;

constexpr uint32_t gain(int32_t level) noexcept {
    if (level <= 0) return 0;
    constexpr uint64_t half_decibel = 4054710589; // 10^(-0.5/20) * 2^32
    uint64_t value = uint64_t{1} << 32;
    for (; level < kMaxLevel; ++level) value = (value * half_decibel) >> 32;
    return static_cast<uint32_t>((value + (1u << 15)) >> 16);
}

constexpr uint32_t approach(uint32_t from, uint32_t to) noexcept {
    if (from < to) return to - from > kRampStep ? from + kRampStep : to;
    return from - to > kRampStep ? from - kRampStep : to;
}

// Scale a binary32 word and round once, to a signed sample with this many bits.
constexpr int32_t to_pcm(uint32_t word, uint32_t gain, unsigned bits) noexcept {
    const uint32_t exponent = (word >> 23) & 255;
    const uint32_t fraction = word & 0x7fffff;
    const bool negative = word >> 31;
    if (gain == 0 || (exponent == 255 && fraction)) return 0;
    const int64_t limit = (int64_t{1} << (bits - 1)) - !negative;
    int64_t magnitude = limit;
    // 24-bit significand times 2^(E - 127 - 23), gain times 2^-16, full scale 2^(bits - 1).
    const int32_t shift = 127 + 23 + 16 + 1 - static_cast<int32_t>(exponent + bits);
    if (shift > 41) return 0;
    if (shift > 0) {
        const uint64_t product = uint64_t{0x800000u | fraction} * gain;
        magnitude = static_cast<int64_t>((product + (uint64_t{1} << (shift - 1))) >> shift);
        if (magnitude > limit) magnitude = limit;
    }
    return static_cast<int32_t>(negative ? -magnitude : magnitude);
}

// The other way, for a sample of up to 24 bits, which binary32 holds exactly.
constexpr uint32_t to_float(int32_t sample, unsigned bits) noexcept {
    if (sample == 0) return 0;
    const uint32_t magnitude = sample < 0 ? -static_cast<uint32_t>(sample) : static_cast<uint32_t>(sample);
    const uint32_t top = 31 - static_cast<uint32_t>(__builtin_clz(magnitude));
    const uint32_t exponent = 127 + top - (bits - 1);
    return (sample < 0 ? 1u << 31 : 0) | exponent << 23 | ((magnitude << (23 - top)) & 0x7fffff);
}

} // namespace pectin::volume
