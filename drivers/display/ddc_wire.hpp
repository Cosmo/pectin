// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>

namespace pectin::ddc_wire {

struct Read {
    bool valid;
    uint8_t write_address;  // Wire byte including the direction bit
    uint8_t read_address;   // Wire byte following the repeated START
    uint8_t offset;
    uint8_t count;
};

// Plan one combined EDID read in segment zero, staying within one block.
[[nodiscard]] constexpr Read next_read(uint64_t absolute_offset, uint64_t max_count) noexcept {
    constexpr uint64_t block_size = 128;
    if (absolute_offset >= 2 * block_size || max_count == 0) {
        return {};
    }

    const uint64_t remaining = block_size - absolute_offset % block_size;
    return {
        true,
        0xA0,
        0xA1,
        static_cast<uint8_t>(absolute_offset),
        static_cast<uint8_t>(max_count < remaining ? max_count : remaining),
    };
}

}  // namespace pectin::ddc_wire
