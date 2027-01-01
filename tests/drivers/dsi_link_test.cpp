// The registers that a display gets. The first one is the display of pull request 78.
#include "dsi_rp1.hpp"
#include <cassert>
#include <cstdio>
#include <utility>
#include <vector>

using namespace pectin::dsi;

struct Registers {
    uint32_t words[64]{};
    std::vector<std::pair<uint32_t, uint32_t>> writes;
    uint32_t rd32(unsigned r) const {
        assert(!(r & 3) && r < sizeof(words));
        return words[r / 4];
    }
    void wr32(unsigned r, uint32_t value) {
        assert(!(r & 3) && r < sizeof(words));
        words[r / 4] = value;
        writes.emplace_back(r, value);
    }
};
using Writes = std::vector<std::pair<uint32_t, uint32_t>>;

constexpr uint32_t pll_sys = 200000000;

static Panel known() {
    Panel p{};
    p.lanes = 1;
    p.sync_pulses = p.low_power = true;
    p.x = {800, 131, 2, 45};
    p.y = {480, 7, 2, 22};
    p.pixel_hz = 30000000;
    return p;
}

static void known_display() {
    const auto p = known();
    Link link{};
    assert(plan(p, pll_sys, link));
    assert(link.pll.divide == 5 && link.pll.half == 36 && link.speed.code == 18 && link.byte_hz == 90000000);
    assert(link.from_link && link.pixel_divider == 3u << 16 && link.pixel_hz == 30000000 && link.refresh_mhz == 60029);

    Registers host;
    unsigned elapsed = 0;
    const auto delay = [&](unsigned us) { elapsed += us; };
    assert(!start_host(host, p, link, delay));   // the PLL never locks
    assert(elapsed >= 20000 && !host.rd32(4));
    host.wr32(0xb0, 1);
    host.writes.clear();
    assert(start_host(host, p, link, delay));
    assert(host.writes.front() == std::make_pair(4u, 0u) && host.writes.back() == std::make_pair(4u, 1u));
    // Two pictures of 2934 x 511 byte clocks in steps of 255, and 90 MHz / 5 in low power
    const Writes setup{
        {0x34, 1}, {0xa4, 0}, {0x0c, 0}, {0x30, 0}, {0x10, 5}, {0x14, 0}, {0x38, 0xbf00}, {0x68, 0x010f7f00},
        {0x2c, 5}, {0x08, 0xff05}, {0x78, 11759u << 16 | 64}, {0x8c, 0xd00}, {0x3c, 800}, {0x40, 0}, {0x18, 0},
        {0x44, 0}, {0x48, 6}, {0x4c, 135}, {0x50, 2934}, {0x54, 2}, {0x58, 22}, {0x5c, 7}, {0x60, 480}};
    for (const auto &[r, value] : setup) assert(host.rd32(r) == value);
    Writes phy;
    for (size_t i = 0; i + 3 < host.writes.size(); ++i)
        if (host.writes[i].first == 0xb8 && host.writes[i].second >> 16) phy.emplace_back(host.writes[i].second & 0xffff, host.writes[i + 2].second);
    assert((phy == Writes{{0x44, 18}, {0x19, 0x30}, {0x17, 4}, {0x18, 0x82}, {0x18, 7},
                          {0x35, 0}, {0x45, 0}, {0x55, 0}, {0x85, 0}, {0x95, 0}}));
    assert(host.rd32(0x98) == (40u << 16 | 102) && host.rd32(0x9c) == (28u << 16 | 84));
    assert(host.rd32(0x94) == 1 && host.rd32(4) == 1 && host.rd32(0x34) == 1);
    assert(!lanes_ready(host, p, delay));
    host.wr32(0xb0, 0x11);
    assert(lanes_ready(host, p, delay));

    Registers dma;
    configure_dma(dma, p);
    assert(dma.rd32(0x18) == (799u << 16 | 479) && dma.rd32(0x1c) == (1u << 16 | 1));
    assert(dma.rd32(0x20) == (46u << 16 | 23) && dma.rd32(0x24) == (130u << 16 | 6));
    constexpr uint32_t place = 23 | 15 << 5 | 7 << 10, mask = 0x3fc | 0x3fc << 10 | 0x3fc << 20;
    assert(dma.rd32(0x28) == (place | place << 15) && dma.rd32(0x2c) == mask && dma.rd32(0x30) == mask);
    assert(dma.rd32(0x34) == 0x30000 && dma.rd32(4) == 3 && dma.rd32(0) == (63u << 17 | 448u << 3 | 3));
    assert(!dma.rd32(0x10) && !dma.rd32(0x40));
    queue(dma, 0x1234560000ull, p.pitch());
    assert(dma.rd32(0x14) == 3200 && dma.rd32(0x40) == 0x12);
    assert(dma.writes.back() == std::make_pair(0x10u, 0x34560000u));
}

// Four lanes are faster than three bytes per pixel, so the clocks have no exact ratio and PLL_SYS makes the pixels.
static void four_lanes() {
    auto p = known();
    p.lanes = 4;
    p.x = {720, 48, 12, 48};
    p.y = {1280, 16, 4, 12};
    p.pixel_hz = 65000000;
    Link link{};
    assert(plan(p, pll_sys, link) && !link.from_link);
    assert(link.byte_hz > 48000000 && link.byte_hz < 49500000);
    const uint64_t pixels = 32ull * link.byte_hz / 24;
    assert(link.pixel_hz > pixels - 2000 && link.pixel_hz < pixels + 2000);
    const auto quiet = [](unsigned) {};
    const auto mode = [&](Panel panel) {
        Registers host;
        host.wr32(0xb0, 1);
        assert(start_host(host, panel, link, quiet) && host.rd32(0xa4) == 3);
        return host.rd32(0x38);
    };
    assert(mode(p) == 0xaf00);   // sync pulses keep the back porch at high speed
    p.sync_pulses = false;
    assert(mode(p) == 0xbf01);
    p.burst = true;
    p.low_power = false;
    assert(mode(p) == 0x3f02);
    p.pause_clock = p.no_eot = true;
    Registers host;
    host.wr32(0xb0, 1);
    assert(start_host(host, p, link, quiet) && host.rd32(0x94) == 3 && host.rd32(0x2c) == 4 && !host.rd32(0x68));
    const auto lanes = [&](uint32_t status) { host.wr32(0xb0, status); return lanes_ready(host, p, quiet); };
    assert(lanes(0xa91) && !lanes(0x291) && !lanes(0xffffffff));
}

static void formats() {
    const struct { Format format; unsigned bits, host, place, mask; } all[] = {
        {Format::rgb666, 24, 0x104, 21 | 13 << 5 | 5 << 10, 0x3f0 | 0x3f0 << 10 | 0x3f0 << 20},
        {Format::rgb666_packed, 18, 3, 17 | 11 << 5 | 5 << 10, 0x3f0 | 0x3f0 << 10 | 0x3f0 << 20},
        {Format::rgb565, 16, 0, 15 | 10 << 5 | 4 << 10, 0x3e0 | 0x3f0 << 10 | 0x3e0 << 20},
    };
    for (const auto &f : all) {
        auto p = known();
        p.format = f.format;
        Link link{};
        assert(plan(p, pll_sys, link) && link.from_link && bits(f.format) == f.bits);
        assert(link.pixel_divider == (f.bits << 16) / 8);
        Registers dma, host;
        configure_dma(dma, p);
        assert(dma.rd32(0x28) >> 15 == f.place && dma.rd32(0x30) == f.mask);
        host.wr32(0xb0, 1);
        assert(start_host(host, p, link, [](unsigned) {}) && host.rd32(0x10) == f.host);
    }
}

static void limits() {
    Link link{};
    auto p = known();
    p.pixel_hz = 63000000;   // more than 1.5 Gbit/s
    assert(!plan(p, pll_sys, link));
    p.lanes = 2;
    assert(plan(p, pll_sys, link));
    p.lanes = 4;
    p.pixel_hz = 210000000;
    assert(!plan(p, 400000000, link));
    p.pixel_hz = 0;
    assert(!plan(p, pll_sys, link));
    // Every clock that a panel may ask for gets a link with less than two percent of error, or none
    for (unsigned lanes = 1; lanes <= 4; ++lanes)
        for (uint32_t hz = 5000000; hz <= 200000000; hz += 333333) {
            p.lanes = uint8_t(lanes);
            p.pixel_hz = hz;
            if (!plan(p, pll_sys, link)) continue;
            assert(link.pll.half <= 150 && link.pll.divide <= 10 && link.pll.divide >= 2);
            const uint64_t need = 3ull * hz / lanes;
            if (need < 10000000) continue;
            const auto near = [](uint64_t is, uint64_t should) { return is * 100 > should * 97 && is * 100 < should * 103; };
            assert(near(link.byte_hz, need) && near(link.pixel_hz, hz));
            assert(link.byte_hz / 125000 >= link.speed.from);
            const auto *next = &speeds[0];
            while (next != speeds + 39 && next->from <= link.speed.from) ++next;
            assert(next == speeds + 39 || link.byte_hz < next->from * 125000ull);
        }
}

static void stopping() {
    Registers dma;
    configure_dma(dma, known());
    dma.wr32(0x3c, 1);
    assert(stop_dma(dma, [&](unsigned us) {
        assert(us == 100000 && !dma.rd32(4) && dma.rd32(8) == 8 && !(dma.rd32(0) & 3));
        dma.wr32(4, dma_empty);
        dma.wr32(0x3c, 0);
    }));
    assert(!dma.rd32(4));
    assert(stop_dma(dma, [](unsigned) { assert(false); }));   // already idle
    dma.wr32(0x3c, 0xffffffffu);   // RP1 does not answer
    unsigned waited = 0;
    assert(!stop_dma(dma, [&](unsigned us) { waited += us; }) && waited == 100000 && !dma.rd32(4));
    Registers host;
    stop_host(host);
    assert((host.writes == Writes{{0x34, 1}, {0x94, 2}, {4, 0}, {0xa0, 0}}));
    static_assert(!reached(0xffffffffu, 0) && reached(0, 0xffffffffu) && reached(3, 3));
}

static void desktops() {
    const auto of = [](uint32_t w, uint32_t h) {
        Panel p{};
        p.x.active = w;
        p.y.active = h;
        return Desktops(p);
    };
    const auto five = of(800, 480);
    assert(five.count == 5 && five.sizes[0].width == 1280 && five.sizes[0].height == 768);
    assert(five.sizes[1].width == 800 && five.sizes[1].height == 480);
    for (unsigned i = 2; i < 5; ++i) assert(five.sizes[i].width > (i > 2 ? five.sizes[i - 1].width : 800) && five.sizes[i].width < 1280);
    assert(of(1024, 600).sizes[0].height == 768 && of(720, 1280).sizes[0].width == 768);
    assert(of(320, 240).sizes[0].width == 640 && of(320, 240).sizes[0].height == 480);
    assert(of(1920, 1080).count == 1 && of(1200, 1920).count == 1);
    Panel odd{};
    odd.x.active = 1366;
    odd.y.active = 768;
    assert(odd.pitch() == 5504 && odd.bytes() == 5504 * 768 && Desktops(odd).count == 1);
}

int main() {
    known_display();
    four_lanes();
    formats();
    limits();
    stopping();
    desktops();
}
