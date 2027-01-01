// SPDX-License-Identifier: MIT
#pragma once
#include "dsi_panel.hpp"
#include "header_config.hpp"

// Displays on CAM/DISP 0 and 1 as config.txt describes them with Raspberry Pi's overlay vc4-kms-dsi-generic. The
// properties are those of Linux's binding panel-dsi.
namespace pectin::dsi {

struct Config {
    bool reserved[2];   // the connector belongs to a display, not to a camera
    bool connected;     // to `panel`
    Panel panel;
    uint32_t vdm_qos, pll_sys;
};

// Does a list of strings contain this one?
inline bool lists(firmware::FdtValue v, const char *s) noexcept {
    bool same = true;
    for (uint32_t start = 0, i = 0; v.bytes && i < v.size; ++i) {
        // Past the end of s, `same` is false already.
        same = same && v.bytes[i] == uint8_t(s[i - start]);
        if (v.bytes[i]) continue;
        if (same) return true;
        start = i + 1;
        same = true;
    }
    return false;
}

inline bool read_panel(firmware::Tree tree, const char *node, const char *timing, const char *endpoint,
                       Panel &p) noexcept {
    using namespace firmware;
    // Pectin has no driver for a supply, a backlight or a pin that turns the display on.
    const auto needs = [&](const char *key) {
        const auto v = tree.get(node, key);
        return v.bytes && !cells(v, {0u});
    };
    const auto mode = tree.get(node, "mode");
    if (!lists(tree.get(node, "compatible"), "panel-dsi") || !tree.enabled(node) || !cells(tree.get(node, "reg"), {0u}) ||
        needs("power-supply") || needs("backlight") || needs("enable-gpios") || !lists(mode, "MODE_VIDEO")) return false;

    const auto format = tree.get(node, "dsi-color-format");
    if (lists(format, "RGB888")) p.format = Format::rgb888;
    else if (lists(format, "RGB666")) p.format = Format::rgb666;
    else if (lists(format, "RGB666_PACKED")) p.format = Format::rgb666_packed;
    else if (lists(format, "RGB565")) p.format = Format::rgb565;
    else return false;
    p.burst = lists(mode, "MODE_VIDEO_BURST");
    p.sync_pulses = !p.burst && lists(mode, "MODE_VIDEO_SYNC_PULSE");
    p.low_power = lists(mode, "MODE_LPM");
    p.no_eot = lists(mode, "MODE_NO_EOT_PACKET");
    p.pause_clock = lists(mode, "CLOCK_NON_CONTINUOUS");

    const auto lanes = tree.get(endpoint, "data-lanes");
    if (!lanes.bytes || lanes.size % 4 || lanes.size < 4 || lanes.size > 16) return false;
    p.lanes = uint8_t(lanes.size / 4);
    for (unsigned i = 0; i < p.lanes; ++i)
        if (load_be32(lanes.bytes + 4 * i) != i + 1) return false;

    const auto number = [&](const char *key) { return header::number(tree.get(timing, key)); };
    p.pixel_hz = number("clock-frequency");
    p.x = {number("hactive"), number("hfront-porch"), number("hsync-len"), number("hback-porch")};
    p.y = {number("vactive"), number("vfront-porch"), number("vsync-len"), number("vback-porch")};
    p.width_mm = header::number(tree.get(node, "width-mm"));
    p.height_mm = header::number(tree.get(node, "height-mm"));
    const Axis axes[] = {p.x, p.y};
    for (const auto &a : axes)   // RP1 counts each part in twelve bits, less one
        if (!a.active || a.active > 4096 || !a.front || a.front > 4096 || !a.sync || a.sync > 4096 ||
            a.back > 4096 - a.sync) return false;
    const auto first = Desktops(p).sizes[0];
    return p.pixel_hz && first.width >= 640 && first.height >= 480 && first.width <= 4096 && first.height <= 2160;
}

inline Config discover(firmware::Tree tree, const header::Config &ports) noexcept {
    using namespace firmware;
    constexpr auto root = "/axi/pcie@1000120000", rp1 = "/axi/pcie@1000120000/rp1";
#define PECTIN_DSI(at) "/axi/pcie@1000120000/rp1/dsi@" at
#define PECTIN_PANEL(at) PECTIN_DSI(at) "/panel-dsi-generic@0"
    constexpr struct {
        const char *host, *panel, *timing, *endpoint;
        uint32_t base, interrupt, clocks[3];
    } wiring[] = {
        {PECTIN_DSI("110000"), PECTIN_PANEL("110000"), PECTIN_PANEL("110000") "/panel-timing",
         PECTIN_PANEL("110000") "/port/endpoint", 0x40118000, 47, {22, 41, 45}},
        {PECTIN_DSI("128000"), PECTIN_PANEL("128000"), PECTIN_PANEL("128000") "/panel-timing",
         PECTIN_PANEL("128000") "/port/endpoint", 0x40130000, 48, {23, 42, 46}},
    };
#undef PECTIN_PANEL
#undef PECTIN_DSI
    Config c{};
    const auto clock = tree.ph(header::clockPath), oscillator = tree.ph("/clocks/clk_xosc"), parent = tree.ph(rp1);
    c.pll_sys = header::rate(tree, 3);
    const bool usable = ports.valid && ports.interruptMap && clock && oscillator && parent && c.pll_sys &&
        cells(tree.get(rp1, "interrupt-parent"), {parent}) &&
        cells(tree.get("/clocks/clk_xosc", "clock-frequency"), {50000000u});
    for (uint8_t port = 0; port < 2; ++port) {
        const auto &w = wiring[port];
        if (!tree.enabled(w.host) || !text(tree.get(w.host, "compatible"), "raspberrypi,rp1dsi")) continue;
        c.reserved[port] = true;
        Panel panel{};
        panel.port = port;
        if (c.connected || !usable ||
            !cells(tree.get(w.host, "reg"), {0xc0u, w.base, 0u, 0x1000u, 0xc0u, w.base + 0x4000u, 0u, 0x1000u,
                                             0xc0u, w.base + 0x8000u, 0u, 0x1000u}) ||
            !cells(tree.get(w.host, "interrupts"), {w.interrupt, 4u}) ||
            !cells(tree.get(w.host, "clocks"), {clock, w.clocks[0], clock, w.clocks[1], clock, w.clocks[2],
                                                oscillator, clock, 3u}) ||
            !cells(tree.get(w.host, "assigned-clock-rates"), {25000000u}) ||
            !read_panel(tree, w.panel, w.timing, w.endpoint, panel)) continue;
        c.connected = true;
        c.panel = panel;
    }
    // The root complex of RP1. Do not replace another policy or guess priorities that the tree does not give.
    const auto qos = tree.get(root, "brcm,vdm-qos-map");
    if (c.connected && qos.size == 8 && !tree.get(root, "brcm,fifo-qos-map").bytes) {
        for (unsigned i = 0; i < 8; ++i) {
            if (qos.bytes[i] > 15) {
                c.vdm_qos = 0;
                break;
            }
            c.vdm_qos |= uint32_t(qos.bytes[i]) << (4 * i);
        }
    }
    return c;
}

} // namespace pectin::dsi
