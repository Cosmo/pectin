// SPDX-License-Identifier: MIT
#pragma once
#include "dsi_panel.hpp"

// The DSI host, its D-PHY and the DMA engine that feeds it, one of each per CAM/DISP connector of RP1.
// Started by Viet Nhat Thai for one display (pull request 78). The registers of RP1 and the order of the steps are
// from Raspberry Pi's Linux driver, drivers/gpu/drm/rp1/rp1-dsi in raspberrypi/linux. The host and the PHY are
// Synopsys parts. Microchip's manual for the SAMA7D65 describes the same ones in its chapter on DSI:
// https://onlinedocs.microchip.com/oxy/GUID-82119957-1E11-4B69-84AC-EF0EA08F5595-en-US-5/GUID-9F167F36-DE62-47BB-9373-CD9F6110452B.html
namespace pectin::dsi {

// What the PHY needs to know about the speed of a lane, from this many Mbit/s on: its range code, and how many byte
// clocks the clock lane and the data lanes take between low power (LP) and high speed (HS). Up to 999 Mbit/s the
// manual has all of it ("High-Speed Frequency Range Control Operation", "Clock Lane in Low-Power Mode"). Above that
// it only has the codes, and the byte clocks are the ones that Linux uses.
struct Speed {
    uint16_t from;
    uint8_t code, clock_to_hs, clock_to_lp, data_to_hs, data_to_lp;
};
inline constexpr Speed speeds[] = {
    {80, 0x00, 32, 20, 26, 13}, {90, 0x20, 35, 23, 28, 14}, {100, 0x40, 32, 22, 26, 13},
    {110, 0x02, 31, 20, 27, 13}, {130, 0x22, 33, 22, 26, 14}, {140, 0x42, 33, 21, 26, 14},
    {150, 0x04, 32, 20, 27, 13}, {170, 0x24, 36, 23, 30, 15}, {180, 0x44, 40, 22, 33, 15},
    {200, 0x06, 40, 22, 33, 15}, {220, 0x26, 44, 24, 36, 16}, {240, 0x46, 48, 24, 38, 17},
    {250, 0x08, 48, 24, 38, 17}, {270, 0x28, 50, 27, 41, 18}, {300, 0x0a, 56, 28, 45, 18},
    {330, 0x2a, 59, 28, 48, 19}, {360, 0x4a, 61, 30, 50, 20}, {400, 0x0c, 67, 31, 55, 21},
    {450, 0x2c, 73, 31, 59, 22}, {500, 0x0e, 79, 36, 63, 24}, {550, 0x2e, 83, 37, 68, 25},
    {600, 0x10, 90, 38, 73, 27}, {650, 0x30, 95, 40, 77, 28}, {700, 0x12, 102, 40, 84, 28},
    {750, 0x32, 106, 42, 87, 30}, {800, 0x52, 113, 44, 93, 31}, {850, 0x72, 118, 47, 98, 32},
    {900, 0x14, 124, 47, 102, 34}, {950, 0x34, 130, 49, 107, 35}, {1000, 0x54, 135, 51, 111, 37},
    {1050, 0x74, 139, 51, 114, 38}, {1100, 0x16, 146, 54, 120, 40}, {1150, 0x36, 153, 57, 125, 41},
    {1200, 0x56, 158, 58, 130, 42}, {1250, 0x76, 163, 58, 135, 44}, {1300, 0x18, 168, 60, 140, 45},
    {1350, 0x38, 172, 64, 144, 47}, {1400, 0x58, 176, 65, 148, 48}, {1450, 0x78, 181, 66, 153, 50},
};
inline constexpr uint64_t slowest_lane = 80000000, fastest_lane = 1500000000;   // bits per second

// The PLL of the PHY turns the reference into bits: reference / divide * multiply. The manual allows 5 to 40 MHz after
// the division and only even multipliers, so half of one is what counts here.
struct Pll {
    static constexpr uint64_t reference = 50000000;
    uint32_t divide, half;
    constexpr uint64_t rate() const { return 2 * half * reference / divide; }
    constexpr uint64_t error(uint64_t wanted) const { return rate() < wanted ? wanted - rate() : rate() - wanted; }

    static constexpr Pll nearest(uint64_t wanted) {
        const auto with = [=](uint32_t divide) {
            return Pll{divide, uint32_t((wanted * divide + reference) / (2 * reference))};
        };
        Pll best = with(2);
        for (uint32_t divide = 3; divide <= 10; ++divide)
            if (const auto other = with(divide); other.error(wanted) < best.error(wanted)) best = other;
        return best;
    }
};

struct Link {
    uint32_t byte_hz, pixel_hz, refresh_mhz;
    Pll pll;
    bool from_link;          // the pixel clock comes from the link, or else from PLL_SYS
    uint32_t pixel_divider;  // 16.16
    Speed speed;
};

// False if RP1 cannot send this picture. pll_sys: the rate of PLL_SYS in Hz.
constexpr bool plan(const Panel &p, uint32_t pll_sys, Link &link) {
    constexpr uint32_t fastest_pixels = 200000000;
    if (!p.pixel_hz || p.pixel_hz > fastest_pixels) return false;
    const uint32_t bpp = bits(p.format), wire = 8u * p.lanes;
    const uint64_t needed = uint64_t(p.pixel_hz) * bpp / p.lanes;
    if (needed > fastest_lane) return false;
    const uint64_t wanted = needed < slowest_lane ? slowest_lane : needed;
    link.pll = Pll::nearest(wanted);
    if (link.pll.error(wanted) > wanted / 50) return false;   // 60 Hz may become 58.8 to 61.2
    const uint64_t lane = link.pll.rate();
    for (const auto &speed : speeds)
        if (lane >= speed.from * 1000000ull) link.speed = speed;
    link.byte_hz = uint32_t(lane / 8);

    // An exact ratio of both clocks where the link is the faster one.
    link.from_link = bpp >= wire;
    const uint64_t source = link.from_link ? link.byte_hz : pll_sys, pixel = uint64_t(wire) * link.byte_hz / bpp;
    if (!pixel || pixel > source) return false;
    const uint64_t divider = ((source << 16) + pixel / 2) / pixel;
    if (divider > 255u << 16) return false;
    link.pixel_divider = uint32_t(divider);
    link.pixel_hz = uint32_t((source << 16) / divider);
    const uint64_t frame = uint64_t(p.x.total()) * p.y.total();
    link.refresh_mhz = uint32_t((1000ull * link.pixel_hz + frame / 2) / frame);
    return true;
}

constexpr uint32_t counts(uint32_t columns, uint32_t rows) { return ((columns - 1) << 16) | (rows - 1); }

// Bit 5, an error, stays off as in Linux: it comes with every new picture and means nothing.
inline constexpr uint32_t dma_ready = 1u, dma_underflow = 1u << 1, dma_empty = 1u << 3;

// RP1 reads BGRA and passes the top bits of each color on to the host.
template<class IO> void configure_dma(IO &io, const Panel &p) {
    const auto fields = [](uint32_t r, uint32_t g, uint32_t b, unsigned width) { return r | (g << width) | (b << 2 * width); };
    constexpr uint32_t top6 = 0x3f0, top5 = 0x3e0;
    uint32_t to = fields(23, 15, 7, 5), mask = fields(0x3fc, 0x3fc, 0x3fc, 10);
    if (p.format == Format::rgb666) to = fields(21, 13, 5, 5), mask = fields(top6, top6, top6, 10);
    if (p.format == Format::rgb666_packed) to = fields(17, 11, 5, 5), mask = fields(top6, top6, top6, 10);
    if (p.format == Format::rgb565) to = fields(15, 10, 4, 5), mask = fields(top5, top6, top5, 10);
    io.wr32(0x18, counts(p.x.active, p.y.active));
    io.wr32(0x1c, counts(p.x.sync, p.y.sync));
    io.wr32(0x20, counts(p.x.back + p.x.sync, p.y.back + p.y.sync));
    io.wr32(0x24, counts(p.x.front, p.y.front));
    io.wr32(0x28, fields(23, 15, 7, 5) | (to << 15));
    io.wr32(0x2c, fields(0x3fc, 0x3fc, 0x3fc, 10));
    io.wr32(0x30, mask);
    io.wr32(0x34, 3 << 16); // four bytes per pixel
    io.wr32(0x0c, 0x782b0); // FIFO low/high thresholds and bus priorities
    io.wr32(0x08, 0x7f);
    io.wr32(0x04, dma_ready | dma_underflow);
    io.wr32(0x00, (63u << 17) | (448u << 3) | 3u); // porches, sync, watermark, repeat and arm
}

template<class IO> bool dma_idle(IO &io) { return !(io.rd32(0x3c) & 0xf8f); }

// Lets the current picture end while the pixel clock still runs. False: the engine may still read memory.
template<class IO, class Wait> bool stop_dma(IO &io, Wait wait) {
    io.wr32(4, 0);
    io.wr32(8, dma_empty);
    io.wr32(0, io.rd32(0) & ~3u);
    if (dma_idle(io)) return true;
    wait(100000);
    io.wr32(4, 0);
    return dma_idle(io);
}

// The next picture. The low half of the address commits both, for the next frame.
template<class IO> void queue(IO &io, uint64_t bus, uint32_t pitch) {
    io.wr32(0x14, pitch);
    io.wr32(0x40, uint32_t(bus >> 32));
    io.wr32(0x10, uint32_t(bus));
}

template<class IO> void stop_host(IO &io) {
    io.wr32(0x34, 1); // command mode
    io.wr32(0x94, 2); // the clock lane leaves high speed
    io.wr32(0x04, 0);
    io.wr32(0xa0, 0);
}

template<class IO, class Delay> bool ready(IO &io, unsigned offset, uint32_t mask, Delay delay) {
    for (unsigned i = 0; i < 1000; ++i) {
        const auto word = io.rd32(offset);
        if (word == 0xffffffffu) return false;
        if ((word & mask) == mask) return true;
        delay(20);
    }
    return false;
}

// All data lanes rest and can start a transfer.
template<class IO, class Delay> bool lanes_ready(IO &io, const Panel &p, Delay delay) {
    constexpr uint32_t stopped[] = {1u << 4, 1u << 7, 1u << 9, 1u << 11};
    uint32_t mask = 0;
    for (unsigned i = 0; i < p.lanes; ++i) mask |= stopped[i];
    return ready(io, 0xb0, mask, delay);
}

// The test interface of the PHY takes the number of a register while its clock falls, and the value while it rises.
template<class IO> void set_phy(IO &io, unsigned number, unsigned value) {
    constexpr unsigned clock = 0xb4, data = 0xb8, is_number = 1u << 16, high = 2;
    io.wr32(data, is_number | number);
    io.wr32(clock, 0);
    (void)io.rd32(data);
    io.wr32(data, value);
    io.wr32(clock, high);
}

template<class IO, class Delay> void start_phy(IO &io, const Link &link, Delay delay) {
    constexpr unsigned power = 0xa0, clock = 0xb4, data = 0xb8, high = 2, clear = 1;
    io.wr32(power, 0);
    io.wr32(clock, high);
    io.wr32(data, 0);
    io.wr32(clock, high | clear);
    delay(1);
    io.wr32(clock, high);
    delay(1);
    set_phy(io, 0x44, link.speed.code);
    set_phy(io, 0x19, 0x30);   // use the two numbers below
    set_phy(io, 0x17, link.pll.divide - 1);
    const unsigned multiply = 2 * link.pll.half - 1;
    set_phy(io, 0x18, 0x80 | (multiply >> 5));
    set_phy(io, 0x18, multiply & 31);
    constexpr unsigned swaps[] = {0x35, 0x45, 0x55, 0x85, 0x95};   // clock, then data lanes
    for (unsigned lane : swaps) set_phy(io, lane, 0);
    delay(1);
    io.wr32(power, 1);
    delay(1);
    io.wr32(power, 3);
}

// Up to the lock of the PLL. The pixel clock may start afterwards, then video mode.
template<class IO, class Delay> bool start_host(IO &io, const Panel &p, const Link &link, Delay delay) {
    const uint32_t bpp = bits(p.format), wire = 8u * p.lanes;
    const auto on_wire = [=](uint32_t pixels) { return bpp * pixels / wire; };

    // The lanes may rest in all blanking. With sync pulses and no exact ratio of the clocks, the back porch stays at
    // high speed, because the time to rest and return would shift the picture.
    enum : uint32_t { pulses = 0, events = 1, burst = 2, back_porch_rests = 1u << 12, all_rest = 0x3f00, commands_rest = 0x8000 };
    uint32_t mode = p.burst ? burst : p.sync_pulses ? pulses : events;
    mode |= mode == pulses && !link.from_link ? all_rest & ~back_porch_rests : all_rest;
    if (p.low_power) mode |= commands_rest;

    // Low power runs at up to 20 MHz, and the divider has to be at least 2.
    const uint32_t escape = link.byte_hz > 40000000 ? (link.byte_hz + 19999999) / 20000000 : 2;
    // The lanes rest once in a picture. The host reports an error if they haven't for two pictures.
    constexpr uint32_t tick = 255, longest = 0xffff;
    const uint64_t two_pictures = 2ull * on_wire(p.x.total()) * p.y.total() / tick;
    const uint32_t patience = two_pictures < longest ? uint32_t(two_pictures) : longest;

    // The host is off, so the order doesn't matter. 0x18 stays 0, because no commands are sent beside the picture.
    const uint32_t format = p.format == Format::rgb888 ? 5 : p.format == Format::rgb666 ? 0x104 : p.format == Format::rgb666_packed ? 3 : 0;
    io.wr32(0x04, 0);
    io.wr32(0x08, tick << 8 | escape);
    io.wr32(0x0c, 0);   // virtual channel
    io.wr32(0x10, format);
    io.wr32(0x14, 0);   // polarity
    io.wr32(0x18, 0);
    io.wr32(0x2c, p.no_eot ? 4 : 5);   // bus turnaround and end of transmission packets
    io.wr32(0x30, 0);
    io.wr32(0x34, 1);   // command mode
    io.wr32(0x38, mode);
    io.wr32(0x3c, p.x.active);   // one packet per line
    io.wr32(0x40, 0);
    io.wr32(0x44, 0);
    io.wr32(0x48, on_wire(p.x.sync));
    io.wr32(0x4c, on_wire(p.x.back));
    io.wr32(0x50, on_wire(p.x.total()));
    io.wr32(0x54, p.y.sync);
    io.wr32(0x58, p.y.back);
    io.wr32(0x5c, p.y.front);
    io.wr32(0x60, p.y.active);
    io.wr32(0x68, p.low_power ? 0x010f7f00 : 0);
    io.wr32(0x78, patience << 16 | 64);
    io.wr32(0x8c, 0xd00);   // time for a bus turnaround
    io.wr32(0x98, uint32_t(link.speed.clock_to_lp) << 16 | link.speed.clock_to_hs);
    io.wr32(0x9c, uint32_t(link.speed.data_to_lp) << 16 | link.speed.data_to_hs);
    io.wr32(0xa4, p.lanes - 1u);
    start_phy(io, link, delay);
    if (!ready(io, 0xb0, 1, delay)) return false;
    io.wr32(0x94, p.pause_clock ? 3 : 1);
    io.wr32(0x04, 1);
    return true;
}

} // namespace pectin::dsi
