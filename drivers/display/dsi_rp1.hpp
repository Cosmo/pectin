// SPDX-License-Identifier: MIT
#pragma once
#include "dsi_link.hpp"

// The display on CAM/DISP that bootdev::display_port() describes. The caller runs start(), blank() and flip() one
// at a time.
namespace pectin::dsi {

// Shows the picture at this address. `vblank` runs in the interrupt of each frame.
bool start(uint64_t physical, void (*vblank)(uint64_t)) noexcept;
uint32_t refresh_mhz() noexcept;
// False while the hardware may still read a picture.
bool idle() noexcept;
// Stops the link or starts it again, with the newest picture.
bool blank(bool off) noexcept;

// The picture of the next frame. It is on the screen, and the one before free, once frame() has reached the result.
uint32_t flip(uint64_t physical) noexcept;
uint32_t frame() noexcept;
void wait_frame(uint32_t previous, uint64_t timeout_us) noexcept;
constexpr bool reached(uint32_t current, uint32_t target) { return current - target < 0x80000000u; }

} // namespace pectin::dsi
