// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

// Synopsys DesignWare I2S block, making the clock for one card with two channels each way. The registers and the
// order of the steps come from Raspberry Pi's Linux driver, sound/soc/dwc.
namespace pectin::i2s::block {

inline constexpr uint32_t kEnable = 0x000, kReceive = 0x004, kSend = 0x008, kClock = 0x00c, kFrame = 0x010,
                          kFlushReceive = 0x014, kFlushSend = 0x018, kReceiveData = 0x1c0, kResetReceive = 0x1c4,
                          kSendData = 0x1c8, kResetSend = 0x1cc, kDma = 0x200;
// Each pair of channels has a set of these.
inline constexpr uint32_t kPairs = 4, kPairStride = 0x40;
inline constexpr uint32_t kReceivePair = 0x28, kSendPair = 0x2c, kReceiveBits = 0x30, kSendBits = 0x34, kMask = 0x3c,
                          kReceiveLevel = 0x48, kSendLevel = 0x4c;

inline constexpr uint32_t kFrame64 = 0x10; // 32 bit clocks for each channel
inline constexpr uint32_t kBits32 = 5;
inline constexpr uint32_t kAllMasked = 0x33;
inline constexpr uint32_t kDmaReceive = 1u << 16 | 1u << 0, kDmaSend = 1u << 17 | 1u << 8;
// The FIFOs hold 16 samples. DMA moves four at a time, so it is asked once four have room or have arrived.
inline constexpr uint32_t kFifo = 16, kBurst = 4;

// Also turns off the pairs that are on after a reset.
template <class IO>
void stop(IO &io) {
    io.wr32(kDma, 0);
    io.wr32(kClock, 0);
    io.wr32(kSend, 0);
    io.wr32(kReceive, 0);
    for (uint32_t pair = 0; pair < kPairs; ++pair) {
        io.wr32(kPairStride * pair + kSendPair, 0);
        io.wr32(kPairStride * pair + kReceivePair, 0);
        io.wr32(kPairStride * pair + kMask, kAllMasked);
    }
    io.wr32(kEnable, 0);
}

// The bit clock runs and DMA waits for requests. Both directions start with the same frame.
template <class IO>
void start(IO &io, bool receive) {
    stop(io);
    io.wr32(kEnable, 1);
    io.wr32(kFrame, kFrame64);
    io.wr32(kFlushSend, 1);
    io.wr32(kResetSend, 1);
    io.wr32(kSendBits, kBits32);
    io.wr32(kSendLevel, kFifo - kBurst - 1);
    io.wr32(kSendPair, 1);
    if (receive) {
        io.wr32(kFlushReceive, 1);
        io.wr32(kResetReceive, 1);
        io.wr32(kReceiveBits, kBits32);
        io.wr32(kReceiveLevel, kBurst - 1);
        io.wr32(kReceivePair, 1);
        io.wr32(kReceive, 1);
    }
    io.wr32(kSend, 1);
    io.wr32(kDma, kDmaSend | (receive ? kDmaReceive : 0));
    io.wr32(kClock, 1);
}

} // namespace pectin::i2s::block
