#pragma once
#include "dsi_link.hpp"

namespace pectin { struct IOService; }

namespace pectin::dsi {

bool start(uint64_t physical, void (*vblank)(uint64_t)) noexcept;
void shutdown() noexcept;
void start_touch(IOService *provider) noexcept;
bool idle() noexcept;
bool blank(bool off) noexcept;
bool read_touch(uint8_t *report, unsigned size) noexcept;

// On success target names the first DMA ready interrupt after submission.
bool flip(uint64_t physical, uint32_t &target) noexcept;
uint32_t frame() noexcept;
// False means the link is shutting down. Use frame() to distinguish a timeout.
bool wait_frame(uint32_t previous, uint64_t timeout_us) noexcept;
constexpr bool reached(uint32_t current, uint32_t target) {
    return uint32_t(current - target) < 0x80000000u;
}

} // namespace pectin::dsi
