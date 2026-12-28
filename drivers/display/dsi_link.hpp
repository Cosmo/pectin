// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// RP1 DSI0 and the TC358762 link described by vc4-kms-dsi-7inch.
// Register and timing references are in docs/displays.md.
namespace pectin::dsi {

constexpr bool known_controller(uint8_t revision) {
    return revision == 0xde || revision == 0xc3;
}

inline constexpr uint8_t port_a = 0x81, port_b = 0x82, port_c = 0x83, power = 0x85, pwm = 0x86;

// Keep the video clock running until the glass is dark. Each controller
// write includes the inter-command delay. A NACK must not skip later rails.
template<class Write, class Sleep> bool power_down(Write put, Sleep sleep) {
    bool ok = put(pwm, 0);
    ok &= put(port_a, 0);
    ok &= put(port_b, 2); // LCD_VCC_N high, main rail off
    ok &= put(port_c, 0); // LED off, LCD, bridge and touch held in reset
    sleep(30);
    ok &= put(power, 0);
    return ok;
}

struct Axis {
    uint32_t active, front, sync, back;
    constexpr uint32_t total() const { return active + front + sync + back; }
};
inline constexpr Axis x{800, 131, 2, 45}, y{480, 7, 2, 22};
inline constexpr uint32_t pitch = x.active * 4, bytes = pitch * y.active;
// Keep Setup Assistant's navigation controls visible. The smaller desktops
// trade window space for larger text, without changing DMA or touch geometry.
struct Desktop {
    uint32_t width, height;
};
inline constexpr Desktop boot{1280, 768};
inline constexpr Desktop scaled[] = {{1000, 600}, {1120, 672}, {1200, 720}};
constexpr bool desktop(uint32_t width, uint32_t height) {
    if (width == boot.width && height == boot.height) return true;
    for (auto size : scaled)
        if (width == size.width && height == size.height) return true;
    return false;
}
static_assert(boot.width * y.active == boot.height * x.active);
static_assert([] {
    uint32_t last = x.active;
    for (auto size : scaled) {
        if (size.width <= last || size.width * y.active != size.height * x.active) return false;
        last = size.width;
    }
    return last < boot.width;
}());

inline constexpr uint32_t pixel_hz = 30000000;
inline constexpr uint32_t refresh_mhz = (1000ull * pixel_hz + x.total() * y.total() / 2) /
                                        (x.total() * y.total());

// RP1 reads little-endian BGRA and sends the top eight bits of each
// component to the DPI input of the host. No alpha or cursor plane.
constexpr uint32_t counts(uint32_t columns, uint32_t rows) {
    return ((columns - 1) << 16) | (rows - 1);
}

inline constexpr uint32_t dma_ready = 1u, dma_underflow = 1u << 1, dma_empty = 1u << 3, dma_error = 1u << 5;
inline constexpr uint32_t dma_faults = dma_underflow | dma_error;
template<class IO> void configure_dma(IO &io) {
    constexpr unsigned msbs = 23 | (15 << 5) | (7 << 10);
    constexpr unsigned mask = 0x3fc | (0x3fc << 10) | (0x3fc << 20);
    io.wr32(0x18, counts(x.active, y.active));
    io.wr32(0x1c, counts(x.sync, y.sync));
    io.wr32(0x20, counts(x.back + x.sync, y.back + y.sync));
    io.wr32(0x24, counts(x.front, y.front));
    io.wr32(0x28, msbs | (msbs << 15));
    io.wr32(0x2c, mask);
    io.wr32(0x30, mask);
    io.wr32(0x34, 3 << 16); // four bytes per pixel
    io.wr32(0x0c, 0x782b0); // FIFO low/high thresholds and bus priorities
    io.wr32(0x08, 0x7f);
    io.wr32(0x04, dma_ready | dma_faults);
    io.wr32(0x00, (63u << 17) | (448u << 3) | 3u); // porches, sync, watermark, repeat and arm
}

template<class IO> bool dma_idle(IO &io) {
    return !(io.rd32(0x3c) & 0xf8f);
}

// Check the status before removing the pixel clock. If the engine is
// still busy, the caller must retain the submitted memory.
template<class IO, class Wait> bool stop_dma(IO &io, Wait wait) {
    io.wr32(4, 0);
    io.wr32(8, dma_empty);
    io.wr32(0, io.rd32(0) & ~3u);
    if (dma_idle(io)) return true;
    wait(100000);
    io.wr32(4, 0);
    return dma_idle(io);
}

template<class IO> void stop_host(IO &io) {
    io.wr32(0x34, 1); // command mode
    io.wr32(0x94, 2); // release the continuous high-speed clock
    io.wr32(0x04, 0);
    io.wr32(0xa0, 0);
}

template<class IO> void queue(IO &io, uint64_t bus) {
    io.wr32(0x14, pitch);
    io.wr32(0x40, uint32_t(bus >> 32));
    io.wr32(0x10, uint32_t(bus)); // commits both halves for the next frame
}

template<class IO, class Delay>
bool ready(IO &io, unsigned offset, uint32_t mask, uint32_t value, Delay delay) {
    for (unsigned i = 0; i < 1000; ++i) {
        const auto word = io.rd32(offset);
        if (word == 0xffffffffu) return false;
        if ((word & mask) == value) return true;
        delay(20);
    }
    return false;
}

// The D-PHY test interface latches an address on a falling edge and
// data on a rising edge. The 50 MHz reference is fixed by the Pi tree.
template<class IO, class Delay> bool start_host(IO &io, Delay delay) {
    constexpr unsigned multiplier = 72, divisor = 5;
    static_assert(50000000 / divisor * multiplier == pixel_hz * 24);
    constexpr unsigned byte_clocks = 3; // one data lane, RGB888
    constexpr unsigned escape_div = 5; // 90 MHz / 5
    constexpr unsigned timeout = 24 * x.total() * y.active / (7 * 80);
    io.wr32(0x04, 0);
    io.wr32(0x34, 1); // command mode for bridge setup
    io.wr32(0xa4, 0); // one data lane
    io.wr32(0x0c, 0);
    io.wr32(0x30, 0);
    io.wr32(0x10, 5); // RGB888
    io.wr32(0x14, 0);
    io.wr32(0x38, 0xbf00); // sync pulses, low power in blanking and for commands
    io.wr32(0x68, 0x010f7f00);
    io.wr32(0x2c, 5); // EoTp and bus turnaround
    io.wr32(0x08, (80 << 8) | escape_div);
    io.wr32(0x78, (timeout << 16) | 64);
    io.wr32(0x8c, 0xd00);
    io.wr32(0x3c, x.active);
    io.wr32(0x40, 0);
    io.wr32(0x44, 0);
    io.wr32(0x48, x.sync * byte_clocks);
    io.wr32(0x4c, x.back * byte_clocks);
    io.wr32(0x50, x.total() * byte_clocks);
    io.wr32(0x54, y.sync);
    io.wr32(0x58, y.back);
    io.wr32(0x5c, y.front);
    io.wr32(0x60, y.active);

    constexpr unsigned reset = 0xa0, test = 0xb4, data = 0xb8;
    io.wr32(reset, 0);
    io.wr32(test, 2);
    io.wr32(data, 0);
    io.wr32(test, 3);
    delay(1);
    io.wr32(test, 2);
    delay(1);
    const auto phy = [&](unsigned reg, unsigned byte) {
        io.wr32(data, 0x10000 | reg);
        io.wr32(test, 0);
        (void)io.rd32(data);
        io.wr32(data, byte);
        io.wr32(test, 2);
    };
    phy(0x44, 9 << 1); // 700..749 Mbit/s
    phy(0x19, 0x30);
    phy(0x17, divisor - 1);
    phy(0x18, 0x80 | ((multiplier - 1) >> 5));
    phy(0x18, (multiplier - 1) & 31);
    phy(0x35, 0); // no polarity swaps on CLK or D0
    phy(0x45, 0);
    delay(1);
    io.wr32(reset, 1);
    delay(1);
    io.wr32(reset, 3);
    io.wr32(0x98, (40 << 16) | 102); // clock lane HS to LP, LP to HS
    io.wr32(0x9c, (28 << 16) | 84);  // data lane
    constexpr unsigned blank = (x.total() - x.sync) * byte_clocks - 8 - 28 - 84;
    io.wr32(0x18, ((blank / escape_div - 24) / 16) << 16);
    if (!ready(io, 0xb0, 1, 1, delay)) return false; // PLL lock
    io.wr32(0x94, 1); // continuous clock
    io.wr32(0x04, 1);
    return true;
}

template<class IO, class Delay, class Sleep>
bool configure_bridge(IO &host, Delay delay, Sleep sleep) {
    if (!ready(host, 0xb0, 0x10, 0x10, delay)) return false; // D0 in stop state
    const auto empty = [&] { return ready(host, 0x74, 15, 5, delay); };
    if (!empty()) return false;
    const auto reg = [&](uint16_t address, uint32_t value) {
        // Generic long write, VC0, six bytes, both fields little-endian.
        host.wr32(0x70, address | (value << 16));
        host.wr32(0x70, value >> 16);
        host.wr32(0x6c, (6 << 8) | 0x29);
        return empty();
    };
    const auto axis = [&](unsigned base, Axis a) {
        return reg(base, (a.back << 16) | a.sync) && reg(base + 4, (a.front << 16) | a.active);
    };
    if (!reg(0x210, 3) || !reg(0x164, 5) || !reg(0x168, 5) ||
        !reg(0x144, 0) || !reg(0x148, 0) || !reg(0x114, 3)) return false;
    // DPI timing generator, RGB888, negative sync, one-line VS delay.
    if (!reg(0x450, 0) || !reg(0x420, 0x001a0150) || !reg(0x464, 0x040f) ||
        !axis(0x424, x) || !axis(0x42c, y)) return false;
    sleep(100);
    if (!reg(0x104, 1) || !reg(0x204, 1)) return false;
    sleep(100);
    return true;
}

} // namespace pectin::dsi
