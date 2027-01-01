// SPDX-License-Identifier: MIT
#pragma once

#include "vma2_kpi.hpp"

namespace pectin::monitor_service {

// The HDMI port of a framebuffer. False while no monitor is connected to it.
using FindPort = bool (*)(const IOService *framebuffer, uint32_t &port) noexcept;

// Lets apps such as BetterDisplay control the monitor of this framebuffer over DDC/CI.
void publish(IOService *framebuffer, FindPort find) noexcept;

} // namespace pectin::monitor_service
