#pragma once
#include <stdint.h>

namespace pectin {
struct IOService;
namespace rp1 {
// The firmware has already enumerated the single endpoint on PCIe2.
// All consumers use its translated BAR1, including the USB root path.
void initialize() noexcept;
uint64_t base() noexcept;
IOService *provider() noexcept;
// Puts all data from RP1 ahead of the GPU, until the next restart. The firmware leaves it at the lowest priority.
// Only for drivers that can't wait for memory, such as sound and displays, because Ethernet and USB also go ahead
// then, and a busy network slows down the GPU.
void prioritize() noexcept;
} // namespace rp1
} // namespace pectin
