// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

namespace pectin::dsi {

// FT5x06 registers starting at TD_STATUS. Each contact occupies six bytes.
// A single I2C transaction keeps the count and coordinates together.
struct Report {
    uint8_t data[1 + 2 * 6];
};

struct Pointer {
    int32_t x, y; // Normalized IOFixed, 0..1
    bool down;
};

struct Touch {
    bool invert_x, invert_y, swap_xy;
    bool armed = false, release_pending = false;
    uint8_t id = 0, failures = 0;
    Pointer pointer{};

    static constexpr int32_t position(unsigned value, unsigned last, bool inverted) {
        return int32_t((((inverted ? last - value : value) << 16) + last / 2) / last);
    }

    // Never transfer an active drag to another finger. Require a clean
    // all-up report at startup and after losing the original contact.
    template<class Send> void sample(const Report *report, Send send) {
        if (release_pending) {
            Pointer up{pointer.x, pointer.y, false};
            if (!send(up, true)) return;
            pointer = up;
            release_pending = false;
        }
        const unsigned count = report ? report->data[0] & 15 : 15;
        Pointer next = pointer;
        bool valid = count <= 2;
        bool found = false;
        uint8_t selected = id;
        for (unsigned i = 0; valid && i < count; ++i) {
            const auto *p = report->data + 1 + i * 6;
            const unsigned event = p[0] >> 6;
            if (event == 1) continue; // lift
            const unsigned x = ((p[0] & 15) << 8) | p[1];
            const unsigned y = ((p[2] & 15) << 8) | p[3];
            const auto finger = uint8_t(p[2] >> 4);
            valid = event != 3 && finger != 15 && x < 800 && y < 480;
            if (!valid || found || (pointer.down && finger != id)) continue;
            const auto u = position(x, 799, invert_x);
            const auto v = position(y, 479, invert_y);
            next = {swap_xy ? v : u, swap_xy ? u : v, true};
            selected = finger;
            found = true;
        }
        if (!valid) {
            if (failures < 3) ++failures;
            if (failures < 3) return;
            armed = false;
            found = false;
        } else {
            failures = 0;
            if (!count) armed = true;
            else if (!armed && !pointer.down) return;
            if (!found && count) armed = false;
        }
        if (!found) next = {pointer.x, pointer.y, false};
        if (next.down == pointer.down && next.x == pointer.x && next.y == pointer.y) return;
        if (send(next, pointer.down)) {
            pointer = next;
            id = selected;
        } else if (!next.down) {
            release_pending = true;
        }
    }
};

} // namespace pectin::dsi
