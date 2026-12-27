#pragma once
#include "dsi_link.hpp"

namespace pectin { struct IOService; }

namespace pectin::dsi {

bool start(uint64_t physical, void (*vblank)(uint64_t)) noexcept;
void start_touch(IOService *provider) noexcept;
bool idle() noexcept;
bool blank(bool off) noexcept;
bool read_touch(uint8_t *report, unsigned size) noexcept;

// Token for the first DMA ready interrupt after the address was submitted.
uint32_t flip(uint64_t physical) noexcept;
uint32_t frame() noexcept;
void wait_frame(uint32_t previous, uint64_t timeout_us) noexcept;
constexpr bool reached(uint32_t current, uint32_t target) {
    return uint32_t(current - target) < 0x80000000u;
}

} // namespace pectin::dsi
