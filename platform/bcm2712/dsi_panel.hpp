// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

namespace pectin::dsi {

struct Axis {
    uint32_t active, front, sync, back;
    constexpr uint32_t total() const { return active + front + sync + back; }
};

enum class Format : uint8_t { rgb888, rgb666, rgb666_packed, rgb565 };

constexpr unsigned bits(Format format) {
    return format == Format::rgb565 ? 16 : format == Format::rgb666_packed ? 18 : 24;
}

// What Linux's panel-dsi binding says about a display that starts by itself.
struct Panel {
    uint8_t port, lanes;
    Format format;
    bool sync_pulses, burst, low_power, no_eot, pause_clock;
    Axis x, y;
    uint32_t pixel_hz, width_mm, height_mm;
    constexpr uint32_t pitch() const { return (x.active * 4 + 63) & ~63u; }
    constexpr uint32_t bytes() const { return pitch() * y.active; }
};

struct Size {
    uint32_t width, height;
};

// The first is the desktop at startup, the second the panel's own size. Setup Assistant needs 768 lines to show
// its buttons. The GPU makes a larger desktop fit, by a factor of two at most.
struct Desktops {
    Size sizes[5]{};
    unsigned count = 0;
    constexpr explicit Desktops(const Panel &panel) {
        const uint32_t w = panel.x.active, h = panel.y.active, side = w < h ? w : h;
        sizes[count++] = {w, h};
        if (side >= usable) return;
        const uint32_t to = side * 2 < usable ? side * 2 : usable;
        const auto scaled = [=](uint32_t length) {
            return Size{(w * length / side + 1) & ~1u, (h * length / side + 1) & ~1u};
        };
        sizes[0] = scaled(to);
        sizes[count++] = {w, h};
        for (uint32_t i = 1; i < 4; ++i) sizes[count++] = scaled(side + (to - side) * i / 4);
    }
    static constexpr uint32_t usable = 768;
};

} // namespace pectin::dsi
