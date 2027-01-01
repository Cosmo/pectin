// SPDX-License-Identifier: MIT
#pragma once

#include "dma_window.hpp"

namespace pectin::hdmi_dma {

// The channels of HDMI0 and HDMI1. Consult the live mask separately. This does not reserve them.
inline constexpr uint32_t channels[] = {10, 9};
// Their nodes in the device tree of macOS, from kernel/pack.py.
inline constexpr const char *nodes[] = {"/arm-io/dma10", "/arm-io/dma9"};

// The BCM2712 DMA4 register window starts at channel 6 with a 0x100-byte stride.
constexpr dma_window::Window registers(uint32_t port) noexcept {
    return dma_window::channel_window({0x1000010600ULL, 0x600}, {6, 0x100}, channels[port], 0x7c0);
}
static_assert(registers(0).size == 0x100 && registers(1).size == 0x100);

// The firmware device tree gives channels 6 to 11 the shared interrupts 86 to 91, which the GIC counts from 32.
constexpr uint32_t interrupt(uint32_t channel) noexcept { return 32 + 80 + channel; }

constexpr bool available(uint32_t port, uint32_t mask) noexcept {
    return dma_window::eligible(channels[port], mask);
}

} // namespace pectin::hdmi_dma
