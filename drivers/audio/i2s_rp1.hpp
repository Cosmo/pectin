#pragma once

#include <stdint.h>

// Plays and records through the I2S0 block of RP1, with two channels each way.
namespace pectin::i2s {

// Each frame has a 32-bit word for the left and the right channel, with the sample in the high bits.
inline constexpr uint32_t kChannelCount = 2;
inline constexpr uint32_t kFrameBytes = kChannelCount * sizeof(int32_t);
inline constexpr uint32_t kBlockFrames = 512, kRingFrames = 16 * kBlockFrames;
inline constexpr uint32_t kRingBytes = kRingFrames * kFrameBytes;

// Runs in the interrupt when the output starts over at its first frame, with the time of that.
using WrapHandler = void (*)(void *context, uint64_t time) noexcept;

// Gets the memory and the DMA channels. Only for the thread that starts the drivers.
bool prepare(bool record, WrapHandler on_wrap, void *context) noexcept;
int32_t *output_samples() noexcept;
const int32_t *input_samples() noexcept;

// Both directions run together, on one clock. The buffers start at frame 0.
bool start(uint32_t hz) noexcept;
// False if the hardware didn't stop. It can't start again then.
bool stop() noexcept;

// The frame that the output has reached.
uint32_t frame() noexcept;
// Whether each direction has finished a block since the last call.
bool advanced() noexcept;
void log_state() noexcept;

} // namespace pectin::i2s
