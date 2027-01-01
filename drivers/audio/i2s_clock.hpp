// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

// RP1's audio PLL and the I2S clock behind it, which is the bit clock. Nothing else in Pectin uses this PLL.
// The registers come from Raspberry Pi's Linux driver, drivers/clk/clk-rp1.c.
namespace pectin::i2s {

inline constexpr uint32_t kCrystalHz = 50'000'000;
inline constexpr uint32_t kBitsPerFrame = 64; // Two channels of 32 bits, also for samples with fewer bits

struct ClockSetting {
    uint32_t whole, fraction; // The PLL's multiple of the crystal, with 24 bits for the fraction
    uint32_t divider;         // From the PLL's output to the bit clock

    constexpr bool operator==(const ClockSetting &) const = default;
};

// The output divides the core by 25, in two steps of 5.
inline constexpr uint32_t kOutputStep = 5, kOutputDivider = kOutputStep * kOutputStep;

// For 44.1 and 48 kHz and twice or four times as much.
constexpr ClockSetting clock_setting(uint32_t hz) {
    const uint32_t slowest = hz % 44100 ? 48000 : 44100;
    constexpr uint32_t divider = 20;
    const uint64_t core = uint64_t{slowest} * kBitsPerFrame * divider * kOutputDivider;
    return {static_cast<uint32_t>(core / kCrystalHz),
            static_cast<uint32_t>((((core % kCrystalHz) << 24) + kCrystalHz / 2) / kCrystalHz),
            divider / (hz / slowest)};
}

namespace pll { // At 0x24000 in RP1
inline constexpr uint32_t kStatus = 0x00, kPower = 0x04, kWhole = 0x08, kFraction = 0x0c, kOutput = 0x10, kBytes = 0x14;
inline constexpr uint32_t kLocked = 1u << 31, kReferenceDivider1 = 1; // kStatus
inline constexpr uint32_t kAllOff = 0x3f, kAllOn = 0;                 // kPower
inline constexpr uint32_t kOutputMask = 7u << 16 | 7u << 12, kOutputBits = kOutputStep << 16 | kOutputStep << 12;
} // namespace pll

namespace bit_clock { // At 0x180b4
inline constexpr uint32_t kControl = 0x0, kDivider = 0x4, kBytes = 0x8;
inline constexpr uint32_t kRunning = 1u << 11, kSourceMask = 31u << 5, kSourcePll = 1u << 5;
} // namespace bit_clock

template <class IO>
void stop_clock(IO &clock) {
    clock.wr32(bit_clock::kControl, clock.rd32(bit_clock::kControl) & ~bit_clock::kRunning);
}

// wait(done) returns whether done() became true in time.
template <class IO, class Wait>
bool start_clock(IO &audio_pll, IO &clock, uint32_t hz, Wait &&wait) {
    const ClockSetting s = clock_setting(hz);
    const auto locked = [&] { return (audio_pll.rd32(pll::kStatus) & pll::kLocked) != 0; };
    stop_clock(clock);
    if (!locked() || audio_pll.rd32(pll::kWhole) != s.whole || audio_pll.rd32(pll::kFraction) != s.fraction) {
        audio_pll.wr32(pll::kPower, pll::kAllOff);
        audio_pll.wr32(pll::kStatus, pll::kReferenceDivider1);
        audio_pll.wr32(pll::kWhole, s.whole);
        audio_pll.wr32(pll::kFraction, s.fraction);
        audio_pll.wr32(pll::kPower, pll::kAllOn);
        if (!wait(locked)) return false;
    }
    audio_pll.wr32(pll::kOutput, (audio_pll.rd32(pll::kOutput) & ~pll::kOutputMask) | pll::kOutputBits);
    clock.wr32(bit_clock::kDivider, s.divider);
    const uint32_t control = (clock.rd32(bit_clock::kControl) & ~bit_clock::kSourceMask) | bit_clock::kSourcePll;
    clock.wr32(bit_clock::kControl, control);
    clock.wr32(bit_clock::kControl, control | bit_clock::kRunning);
    return true;
}

} // namespace pectin::i2s
