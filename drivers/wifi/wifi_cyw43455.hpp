#pragma once

namespace pectin::wifi {

// Run once before starting the Bluetooth GPIO worker. Opt-in via pi5_wifi=1.
void probe() noexcept;

// Falling asleep returns once the radio is off, or in a deep sleep the whole chip, which then loses its firmware.
// Waking only starts it, and macOS joins the network again later.
void set_asleep(bool asleep, bool deep = false) noexcept;

}  // namespace pectin::wifi
