#pragma once

#include "axi_dmac.hpp"

// The DMA controller of RP1. It serves the peripherals of RP1, and drivers share it by channel.
namespace pectin::rp1::dma {

// Runs in the interrupt, with the events of the channel (axi_dmac::kEvents) and the time of the interrupt.
using Handler = void (*)(void *context, uint32_t events, uint64_t now) noexcept;

inline constexpr int kNoChannel = -1;

// Hands out a free channel. Only for the thread that starts the drivers.
int take(Handler handler, void *context) noexcept;
void give_back(int channel) noexcept;

// The controller's address of a register at this offset in RP1. See 2.3.1 of the RP1 datasheet.
constexpr uint64_t register_address(uint32_t offset) noexcept { return 0xc0'4000'0000 + offset; }

bool start(int channel, const axi_dmac::Device &device, uint64_t list) noexcept;
// The handler doesn't run again after this. False if the channel still uses its memory.
bool stop(int channel) noexcept;
uint32_t position(int channel, axi_dmac::Direction direction) noexcept;

} // namespace pectin::rp1::dma
