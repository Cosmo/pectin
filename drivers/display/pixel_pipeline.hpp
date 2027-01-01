// SPDX-License-Identifier: MIT
#pragma once

#include "core_positions.hpp"
#include "hdr.hpp"
#include "rgb_identity.hpp"
#include "word_access.hpp"

namespace pectin::pixel_pipeline {

// These writes require exclusive mappings. The caller checks completion
// separately before publishing the new scanout.
inline constexpr uint32_t hdmi_bytes = 0x300, dvp_bytes = 0x200, csc_bytes = 0x80, valve_bytes = 0x100;

namespace detail {

template<uint32_t Bytes, uint32_t Start, size_t N>
constexpr void store(const auto& region, const uint32_t (&words)[N]) noexcept {
    static_assert(operations::fits(Bytes, Start + (N - 1) * sizeof(uint32_t)));
    uint32_t offset = Start;
    for (uint32_t word : words) {
        region.wr32(offset, word);
        offset += sizeof(uint32_t);
    }
}

} // namespace detail

[[nodiscard]] constexpr bool core(const auto& hdmi, const auto& dvp, const auto& image,
                                  bool ten_bits) noexcept {
    if (!hdmi.valid() || !dvp.valid()) return false;
    constexpr uint32_t format = scheduler::manual_format | scheduler::ignore_vsync_predictions;
    if (!operations::replace<hdmi_bytes, 0xe8, format>(hdmi, format)) return false;

    detail::store<hdmi_bytes, 0xec>(hdmi, {image.x1, image.x2, image.y1});
    detail::store<hdmi_bytes, 0x100>(hdmi, {image.y1});
    detail::store<hdmi_bytes, 0xf8>(hdmi, {image.y2});
    detail::store<hdmi_bytes, 0x104>(hdmi, {image.y2alt});

    // The color depth, for the packer and for the packet that announces it.
    const uint32_t depth = ten_bits ? 5 : 0;
    if (!operations::replace<hdmi_bytes, 0x18c, 0x70f>(hdmi, 0x200 | depth) ||
        !operations::replace<hdmi_bytes, 0x198, 0xffff>(hdmi, 0x10 | depth << 8) ||
        !operations::replace<hdmi_bytes, 0x194, 0x80000000u>(hdmi, 0x80000000u) ||
        !operations::replace<hdmi_bytes, 0x114, 0xf>(hdmi, 0)) return false;
    detail::store<dvp_bytes, 0xbc>(dvp, {0});
    return true;
}

[[nodiscard]] constexpr bool valve(const auto& pv, const auto& counts) noexcept {
    if (!pv.valid()) return false;
    // The second update samples control again after disabling the valve.
    if (!operations::replace<valve_bytes, 0, 1>(pv, 0) ||
        !operations::replace<valve_bytes, 0, 2>(pv, 2)) return false;

    detail::store<valve_bytes, 0x0c>(pv, {counts.first, counts.second});
    detail::store<valve_bytes, 0x04>(pv, {0x20000002, 0});
    detail::store<valve_bytes, 0x14>(pv, {counts.third, counts.fourth});
    detail::store<valve_bytes, 0x34>(pv, {0x20});
    detail::store<valve_bytes, 0x94>(pv, {0x111});

    constexpr uint32_t configured = 0x177002;
    detail::store<valve_bytes, 0>(pv, {configured});
    detail::store<valve_bytes, 0>(pv, {configured | 1});
    return true;
}

[[nodiscard]] constexpr bool colour(const auto& csc, const auto& dvp, const auto& hdmi,
                                    bool ycc422) noexcept {
    if (!csc.valid() || !dvp.valid() || !hdmi.valid()) return false;
    // The values for 4:2:2 are from Linux, vc5_hdmi_csc_setup() in vc4_hdmi.c.
    detail::store<csc_bytes, 0x04>(csc, ycc422 ? display::hdr::ycc_matrix.words : rgb_identity::words);
    detail::store<dvp_bytes, 0xf0>(dvp, {ycc422 ? 8u : 0u, ycc422 ? 0x543210u : 0x354021u});
    detail::store<csc_bytes, 0x2c>(csc, {ycc422 ? 0x80u : 0u});
    detail::store<csc_bytes, 0>(csc, {ycc422 ? 0x7fu : 7u});
    detail::store<hdmi_bytes, 0x7c>(hdmi, {fifo::master_slave_n});
    return true;
}

} // namespace pectin::pixel_pipeline
