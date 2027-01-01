// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>

// Synopsys DesignWare AXI DMA controller, as RP1 has it: eight channels, each fed by one of 64 request lines.
// The registers and the settings for RP1 come from Raspberry Pi's Linux driver, drivers/dma/dw-axi-dmac.
namespace pectin::axi_dmac {

inline constexpr unsigned kChannels = 8;

inline constexpr uint32_t kConfig = 0x10, kEnable = 0x18, kPending = 0x30, kReset = 0x58;
inline constexpr uint32_t kOn = 1u << 0, kInterruptsOn = 1u << 1; // kConfig

constexpr uint32_t channel(unsigned n) { return 0x100 * (n + 1); }
inline constexpr uint32_t kSource = 0x00, kDestination = 0x08, kChannelConfig = 0x20, kList = 0x28,
                          kEventEnable = 0x80, kEvents = 0x88, kSignalEnable = 0x90, kEventClear = 0x98;
inline constexpr uint32_t kBlockDone = 1u << 0, kErrors = 0x3f7fe0; // kEvents

enum class Direction : uint8_t { to_device, to_memory };
enum class Width : uint8_t { bits8, bits16, bits32, bits64, bits128 };
enum class Burst : uint8_t { items1, items4, items8, items16 };

// The register that a channel serves, and how.
struct Device {
    uint64_t address; // as the controller sees it
    uint8_t request;
    Direction direction;
    Width width;
    Burst burst;
};

// One element of a linked list, which describes one block.
struct Item {
    uint64_t source, destination, count, next;
    uint32_t control_lo, control_hi, source_status, destination_status;
    uint64_t status, reserved;
};
static_assert(sizeof(Item) == 64 && offsetof(Item, control_hi) == 0x24);
inline constexpr uint32_t kValid = 1u << 31, kInterruptAfterBlock = 1u << 26; // control_hi

// RP1 moves memory in its full bus width.
inline constexpr Width kMemoryWidth = Width::bits128;

// The first two channels can send eight beats at a time, the others four.
constexpr uint32_t longest_burst(unsigned n) { return n < 2 ? 8 : 4; }

constexpr uint32_t control_lo(const Device &d) {
    const auto field = [](auto value, unsigned at) { return static_cast<uint32_t>(value) << at; };
    constexpr uint32_t source_fixed = 1u << 4, destination_fixed = 1u << 6;
    return d.direction == Direction::to_device
        ? destination_fixed | field(kMemoryWidth, 8) | field(d.width, 11) | field(Burst::items16, 14) | field(d.burst, 18)
        : source_fixed | field(d.width, 8) | field(kMemoryWidth, 11) | field(d.burst, 14) | field(Burst::items16, 18);
}

constexpr uint32_t control_hi(unsigned n) {
    constexpr uint32_t limit_reads = 1u << 6, limit_writes = 1u << 15;
    const uint32_t beats = longest_burst(n) - 1;
    return kValid | kInterruptAfterBlock | limit_reads | beats << 7 | limit_writes | beats << 16;
}

constexpr Item block(const Device &d, unsigned n, uint64_t memory, uint32_t bytes, uint64_t next) {
    const bool out = d.direction == Direction::to_device;
    const auto source_width = static_cast<unsigned>(out ? kMemoryWidth : d.width);
    return {out ? memory : d.address, out ? d.address : memory, (bytes >> source_width) - 1, next,
            control_lo(d), control_hi(n), 0, 0, 0, 0};
}

template <class IO>
void reset(IO &io) {
    io.wr32(kReset, 1);
}
template <class IO>
bool is_reset(IO &io) {
    return io.rd32(kReset) == 0;
}

template <class IO>
bool running(IO &io, unsigned n) {
    return io.rd32(kEnable) & (1u << n);
}

// Works off a list whose items have to be in memory already.
template <class IO>
bool start(IO &io, unsigned n, const Device &d, uint64_t list) {
    if (n >= kChannels || running(io, n)) return false;
    const uint32_t c = channel(n);
    constexpr uint32_t linked_lists = 3u << 0 | 3u << 2;
    const bool out = d.direction == Direction::to_device;
    io.wr32(c + kEventClear, UINT32_MAX);
    io.wr32(c + kChannelConfig, linked_lists | uint32_t{d.request} << (out ? 11 : 4));
    io.wr32(c + kChannelConfig + 4, out ? 1 : 2); // Who controls the flow: this controller, in both directions
    io.wr32(c + kList, static_cast<uint32_t>(list));
    io.wr32(c + kList + 4, static_cast<uint32_t>(list >> 32));
    io.wr32(c + kSignalEnable, kBlockDone | kErrors);
    io.wr32(c + kEventEnable, kBlockDone | kErrors);
    io.wr32(kEnable, 0x101u << n);
    return true;
}

template <class IO>
void silence(IO &io, unsigned n) {
    io.wr32(channel(n) + kSignalEnable, 0);
    io.wr32(channel(n) + kEventEnable, 0);
    io.wr32(channel(n) + kEventClear, UINT32_MAX);
}
// The channel has stopped once it no longer reports running().
template <class IO>
void stop(IO &io, unsigned n) {
    io.wr32(kEnable, 0x100u << n);
}

template <class IO>
uint32_t take_events(IO &io, unsigned n) {
    const uint32_t events = io.rd32(channel(n) + kEvents);
    io.wr32(channel(n) + kEventClear, events);
    return events;
}

// The low half of the address in memory that the channel has reached.
template <class IO>
uint32_t position(IO &io, unsigned n, Direction direction) {
    return io.rd32(channel(n) + (direction == Direction::to_device ? kSource : kDestination));
}

// A buffer that a channel goes round in without end. Its blocks form a circle. The controller marks each item
// as used, and stops with an error at a used one, so renew() has to run once per block.
struct Ring {
    volatile Item *items;
    uint64_t list, memory; // as the controller sees them
    uint32_t blocks, block_bytes;

    void build(const Device &d, unsigned n) const {
        for (uint32_t i = 0; i < blocks; ++i) {
            const Item from = block(d, n, memory + uint64_t{i} * block_bytes, block_bytes,
                                    list + (i + 1) % blocks * sizeof(Item));
            volatile Item &to = items[i];
            to.source = from.source;
            to.destination = from.destination;
            to.count = from.count;
            to.next = from.next;
            to.control_lo = from.control_lo;
            to.control_hi = from.control_hi;
        }
    }
    // The address after the last block means the first one.
    uint32_t offset(uint32_t position) const {
        return (position - static_cast<uint32_t>(memory)) % (blocks * block_bytes);
    }
    // Leaves out the active block and the one before it, whose item the controller may still write.
    void renew(uint32_t offset) const {
        const uint32_t active = offset / block_bytes;
        for (uint32_t ahead = 1; ahead + 1 < blocks; ++ahead) {
            volatile Item &item = items[(active + ahead) % blocks];
            const uint32_t control = item.control_hi;
            if (!(control & kValid)) item.control_hi = control | kValid;
        }
    }
};

} // namespace pectin::axi_dmac
