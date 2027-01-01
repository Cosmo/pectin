#pragma once
#include <stdint.h>

// macOS has one kind of sleep. The board has two.
//
// Light: the memory, USB and Ethernet stay on, and a key press ends it.
// Deep: the board keeps the memory and RP1's own state. Everything else loses
// power. The power button ends it, and so does the clock's alarm for a scheduled wake.
//
// Every sleep starts light. With pmset's standby setting on it turns deep after
// standbydelay seconds. macOS leaves that to a Mac's power controller. Scheduled
// wakes with the screen off in between don't start the delay again.
namespace pectin::sleep {

// Registers that only have to be written back as they were.
struct Block {
    uint64_t base;
    unsigned words;
    bool gpio; // banks of 8 words, the last of which is interrupt status
};
constexpr bool is_kept(const Block &block, unsigned word) noexcept { return !block.gpio || word % 8 != 7; }

// An interrupt controller with separate registers to set and clear its mask.
struct Mask {
    uint64_t base;
    unsigned status, set, clear;
};
template <class Registers> void write_mask(Registers &regs, const Mask &mask, uint32_t value) noexcept {
    regs.wr32(mask.set, value);
    regs.wr32(mask.clear, ~value);
}

// PCIe's shared calibration block has to run again before either link
// (Linux drivers/reset/reset-brcmstb-rescal.c).
template <class Registers, class Pause> bool calibrate(Registers &regs, Pause pause) noexcept {
    constexpr unsigned start = 0, status = 8;
    regs.wr32(start, regs.rd32(start) | 1);
    if (!(regs.rd32(start) & 1)) return false;
    unsigned tries = 0;
    for (; tries < 10 && !(regs.rd32(status) & 1); ++tries) pause(100);
    regs.wr32(start, regs.rd32(start) & ~1u);
    return tries < 10;
}

// pmset's standby and standbydelay
struct Standby {
    bool on;
    uint32_t seconds; // 0 makes every sleep deep from the start
};
// Without a delay the sleep stays light, so that a key always ends it.
constexpr Standby read_standby(bool enabled, bool has_delay, uint64_t seconds) noexcept {
    return {enabled && has_delay, static_cast<uint32_t>(seconds)};
}

// The earlier of two values of the counter. Zero stands for never.
constexpr uint64_t sooner(uint64_t a, uint64_t b) noexcept { return !a || (b && b < a) ? b : a; }

// Whether the bootloader finds the memory again after a deep sleep. On a Pi 500+ it doesn't with SDRAM_BANKLOW=3, and
// other values than the Pi 5's default of 1 are untested. A line below a filter such as [pi4] counts as well: better one
// refusal too many than the loss of everything that is open.
[[gnu::cold, clang::minsize]] constexpr bool keeps_memory(const char *settings) noexcept {
    constexpr char wanted[] = "SDRAM_BANKLOW=1";
    constexpr unsigned value = sizeof(wanted) - 2, other = sizeof(wanted);
    unsigned at = 0; // how much of it this line has so far
    for (;; ++settings) {
        const char c = *settings;
        if (c == '\n' || !c) {
            if (at == value) return false;
            if (!c) return true;
            at = 0;
        } else if (uint8_t(c) > ' ' && at != other) {
            if (c == wanted[at]) ++at;
            else if (at >= value) return false;
            else at = other;
        }
    }
}

void start() noexcept;

// The start of IOPMSystemCapabilityChangeParameters in IOPM.h
struct CapabilityChange {
    uint32_t reference, longest_wait, when, reserved, from, to;
    static constexpr uint32_t will_change = 1, cpu = 1;
    constexpr bool falls_asleep() const noexcept { return (when & will_change) && (from & cpu) && !(to & cpu); }
    constexpr bool wakes() const noexcept { return (when & will_change) && !(from & cpu) && (to & cpu); }
};

// Whether the next sleep is deep, or the one that just ended was. Settled before macOS turns off the first device.
bool is_deep() noexcept;

// Whether pmset's standby setting lets a sleep become deep.
bool can_turn_deep() noexcept;

} // namespace pectin::sleep
