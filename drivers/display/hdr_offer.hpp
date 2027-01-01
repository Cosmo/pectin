// SPDX-License-Identifier: MIT
#pragma once

#include "receiver_gate.hpp"
#include "vc_mailbox.hpp"

namespace pectin::display::hdr {

// Turns a timing into HDR if the display shows it: as RGB, or as YCbCr 4:2:2 where that does not
// fit through the cable. Otherwise the timing is left for SDR.
[[gnu::noinline, gnu::cold]] constexpr bool offer(const mbox::EdidMode &mode, mbox::EdidTiming &t) noexcept {
    const auto fits = [&] { return display_guard::permits(t.link_hz(), mode.max_tmds_mhz, mode.scdc_supported); };
    t.hdr_peak = mode.hdr.peak ? mode.hdr.peak : usual_peak;
    t.ycc422 = false;
    t.ycc422 = mode.hdr.ycc422 && !fits();
    if (mode.is_hdmi && mode.hdr.ready() && t.pclk_hz && fits()) return true;
    t.hdr_peak = 0;
    t.ycc422 = false;
    return false;
}

} // namespace pectin::display::hdr
