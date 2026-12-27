// SPDX-License-Identifier: MIT
#pragma once
#include "dsi_link.hpp"

namespace pectin::dsi {

// The same little-endian palette and (count, index) pairs as Stage-1.
// Validate the whole stream before writing to either cleared buffer.
inline bool splash(const uint8_t *data, unsigned size, uint32_t *front, uint32_t *back) {
    if (!data || size < 8 || !front || !back) return false;
    const auto word = [data](unsigned i) -> unsigned { return data[i] | (data[i + 1] << 8); };
    const unsigned w = word(0), h = word(2), colors = word(4);
    if (!w || w > x.active || !h || h > y.active || !colors || colors > 256) return false;
    const unsigned start = 8 + 4 * colors;
    unsigned end = start, remaining = w * h;
    while (end < size && data[end]) {
        if (size - end < 2 || data[end + 1] >= colors || data[end] > remaining) return false;
        remaining -= data[end];
        end += 2;
    }
    if (end >= size || remaining) return false;

    unsigned offset = (y.active - h) / 2 * x.active + (x.active - w) / 2;
    unsigned column = 0;
    for (unsigned i = start; i < end; i += 2) {
        const unsigned entry = 8 + 4 * data[i + 1];
        const uint32_t pixel = word(entry) | (word(entry + 2) << 16);
        for (unsigned n = data[i]; n; --n) {
            front[offset] = back[offset] = pixel;
            ++offset;
            if (++column == w) {
                offset += x.active - w;
                column = 0;
            }
        }
    }
    return true;
}

} // namespace pectin::dsi
