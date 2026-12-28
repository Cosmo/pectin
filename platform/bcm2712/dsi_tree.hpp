#pragma once
#include "header_config.hpp"

namespace pectin::dsi {

// CAM/DISP0 shares its pins, PHY and interrupt with CSI0. Even an
// unsupported display owns the connector when firmware enables DSI.
struct Config {
    bool reserved, panel, touch, invert_x, invert_y, swap_xy;
    uint32_t bus_clock, vdm_qos;
};

inline Config discover(firmware::Tree tree, const header::Config &ports) noexcept {
    using namespace firmware;
    constexpr auto host = "/axi/pcie@1000120000/rp1/dsi@110000";
    constexpr auto camera = "/axi/pcie@1000120000/rp1/csi@110000";
    constexpr auto bridge = "/axi/pcie@1000120000/rp1/dsi@110000/bridge@0";
    constexpr auto bus = "/axi/pcie@1000120000/rp1/i2c@88000";
    constexpr auto pins = "/axi/pcie@1000120000/rp1/gpio@d0000/rp1_i2c6_38_39";
    constexpr auto supply = "/axi/pcie@1000120000/rp1/i2c@88000/reg_display@45";
    constexpr auto touch = "/axi/pcie@1000120000/rp1/i2c@88000/ts@38";
    constexpr auto panel = "/panel_disp@0";
    Config c{};
    if (!tree.enabled(host) || !text(tree.get(host, "compatible"), "raspberrypi,rp1dsi")) return c;
    c.reserved = true;
    const auto clock = tree.ph(header::clockPath), oscillator = tree.ph("/clocks/clk_xosc");
    const auto rp = tree.ph("/axi/pcie@1000120000/rp1");
    if (!text(tree.get("", "compatible"), "raspberrypi,5-model-b\0brcm,bcm2712") ||
        !ports.valid || !ports.interruptMap || !ports.busClock || !rp ||
        !cells(tree.get("/axi/pcie@1000120000/rp1", "interrupt-parent"), {rp}) ||
        !text(tree.get(camera, "status"), "disabled") ||
        !cells(tree.get(host, "reg"), {0xc0u, 0x40118000u, 0u, 0x1000u,
                                       0xc0u, 0x4011c000u, 0u, 0x1000u,
                                       0xc0u, 0x40120000u, 0u, 0x1000u}) ||
        !cells(tree.get(host, "interrupts"), {47u, 4u}) || !clock || !oscillator ||
        !cells(tree.get(host, "clocks"), {clock, 22u, clock, 41u, clock, 45u, oscillator, clock, 3u}) ||
        !cells(tree.get("/clocks/clk_xosc", "clock-frequency"), {50000000u}) ||
        !cells(tree.get(host, "assigned-clock-rates"), {25000000u})) return c;

    if (!tree.enabled(bus) || !text(tree.get(bus, "compatible"), "snps,designware-i2c") ||
        !cells(tree.get(bus, "reg"), {0xc0u, 0x40088000u, 0u, 0x1000u}) ||
        !cells(tree.get(bus, "interrupts"), {13u, 4u}) ||
        !cells(tree.get(bus, "clocks"), {clock, 12u}) ||
        !cells(tree.get(bus, "clock-frequency"), {100000u}) ||
        !tree.ph(pins) || !cells(tree.get(bus, "pinctrl-0"), {tree.ph(pins)}) ||
        !text(tree.get(pins, "function"), "i2c6") || !text(tree.get(pins, "pins"), "gpio38\0gpio39")) return c;

    const auto power = tree.ph(supply);
    if (!power || !tree.enabled(supply) || !cells(tree.get(supply, "reg"), {0x45u}) ||
        !text(tree.get(supply, "compatible"), "raspberrypi,7inch-touchscreen-panel-regulator") ||
        !tree.enabled(bridge) || !cells(tree.get(bridge, "reg"), {0u}) ||
        !text(tree.get(bridge, "compatible"), "toshiba,tc358762") ||
        !tree.enabled(panel) || !text(tree.get(panel, "compatible"), "raspberrypi,7inch-dsi\0simple-panel") ||
        !cells(tree.get(panel, "power-supply"), {power}) ||
        !cells(tree.get(panel, "backlight"), {power})) return c;

    c.panel = true;
    c.bus_clock = ports.busClock;
    // PCIe2 is the RP1 root complex. Do not replace a FIFO policy or
    // guess a priority for a missing or malformed firmware table.
    constexpr auto root = "/axi/pcie@1000120000";
    const auto qos = tree.get(root, "brcm,vdm-qos-map");
    if (qos.size == 8 && !tree.get(root, "brcm,fifo-qos-map").bytes) {
        uint32_t map = 0;
        for (unsigned i = 0; i < 8; ++i) {
            if (qos.bytes[i] > 15) {
                map = 0;
                break;
            }
            map |= uint32_t(qos.bytes[i]) << (4 * i);
        }
        c.vdm_qos = map;
    }
    c.touch = tree.enabled(touch) && text(tree.get(touch, "compatible"), "edt,edt-ft5506") &&
              cells(tree.get(touch, "reg"), {0x38u}) && cells(tree.get(touch, "vcc-supply"), {power}) &&
              cells(tree.get(touch, "touchscreen-size-x"), {800u}) &&
              cells(tree.get(touch, "touchscreen-size-y"), {480u});
    c.invert_x = tree.get(touch, "touchscreen-inverted-x").bytes != nullptr;
    c.invert_y = tree.get(touch, "touchscreen-inverted-y").bytes != nullptr;
    c.swap_xy = tree.get(touch, "touchscreen-swapped-x-y").bytes != nullptr;
    return c;
}

} // namespace pectin::dsi
