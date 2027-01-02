#pragma once

namespace pectin::i2s_audio {

// The sound card on the 40-pin header, if config.txt names one.
void register_device() noexcept;

} // namespace pectin::i2s_audio
