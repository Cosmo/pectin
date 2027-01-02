#pragma once
#include "i2s_tree.hpp"
namespace pectin::header {
void prepare() noexcept;
void start() noexcept;
// The sound card whose pins are set up. None if something else uses one of them.
i2s::Card sound_card() noexcept;
void switch_amplifier(bool on) noexcept;
}
