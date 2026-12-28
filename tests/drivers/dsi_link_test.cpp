#include "dsi_rp1.hpp"
#include "dsi_splash.hpp"
#include <cstdio>
#include <cassert>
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

static void boot_logo() {
    std::vector<uint32_t> front(bytes / 4), back(bytes / 4);
    auto *file = fopen("platform/bcm2712/pectin.rle", "rb");
    assert(file);
    std::vector<uint8_t> data(65536);
    const auto size = fread(data.data(), 1, data.size(), file);
    assert(feof(file));
    fclose(file);
    assert(!splash(data.data(), size - 1, front.data(), back.data()));
    assert(splash(data.data(), size, front.data(), back.data()));
    assert(front == back);
    unsigned lit = 0;
    for (unsigned i = 0; i < front.size(); ++i) {
        const unsigned col = i % x.active, row = i / x.active;
        if (col < 232 || col >= 568 || row < 128 || row >= 352) assert(!front[i]);
        if (front[i] & 0xffffff) ++lit;
    }
    assert(lit);
    uint8_t small[] = {2,0, 2,0, 1,0, 0,0, 1,2,3,4, 4,0, 0};
    const auto draw = [&] { return splash(small, sizeof(small), front.data(), back.data()); };
    assert(draw());
    for (unsigned i : {239u, 240u})
        assert(back[i * 800 + 399] == 0x04030201 && front[i * 800 + 400] == 0x04030201);
    small[13] = 1;
    assert(!draw());
    small[13] = 0;
    small[12] = 5;
    assert(!draw());
    small[12] = 3;
    assert(!draw());
    small[1] = 4;
    assert(!draw());
}

static void shutdown_sequence() {
    using Write = std::pair<unsigned, unsigned>;
    const std::vector<Write> expected{{0x86, 0}, {0x81, 0}, {0x82, 2}, {0x83, 0}, {0x85, 0}};
    // Fail each individual command. The remaining rails must still go off.
    for (unsigned nack = 0; nack <= expected.size(); ++nack) {
        std::vector<Write> writes;
        unsigned elapsed = 0;
        const bool ok = power_down([&](uint8_t reg, uint8_t value) {
            writes.emplace_back(reg, value);
            return writes.size() != nack;
        }, [&](unsigned ms) {
            assert(writes.size() == 4);
            elapsed += ms;
        });
        assert(ok == (nack == 0) && elapsed == 30 && writes == expected);
    }

    Registers dma;
    configure_dma(dma);
    dma.wr32(0x3c, 1);
    assert(stop_dma(dma, [&](unsigned us) {
        assert(us == 100000 && !dma.rd32(4) && dma.rd32(8) == 8 && !(dma.rd32(0) & 3));
        dma.wr32(4, dma_empty);
        dma.wr32(0x3c, 0);
    }));
    assert(!dma.rd32(4));
    assert(stop_dma(dma, [](unsigned) { assert(false); })); // already idle
    dma.wr32(0x3c, 0xffffffffu); // no PCIe response
    unsigned waited = 0;
    assert(!stop_dma(dma, [&](unsigned us) { waited += us; }));
    assert(waited == 100000 && !dma.rd32(4) && !(dma.rd32(0) & 3));

    Registers host;
    stop_host(host);
    const std::vector<Write> stop{{0x34, 1}, {0x94, 2}, {4, 0}, {0xa0, 0}};
    assert(host.writes == stop);
}

int main() {
    boot_logo();
    shutdown_sequence();
    static_assert(known_controller(0xde) && known_controller(0xc3));
    static_assert(!known_controller(0) && !known_controller(0xff) && !known_controller(0x45));
    static_assert(pitch == 3200 && bytes == 1536000);
    static_assert(refresh_mhz == 60029);
    static_assert(desktop(1280, 768) && !desktop(1280, 720) && !desktop(800, 480));
    static_assert(boot.width == 1280 && boot.height == 768);
    static_assert(desktop(1000, 600) && desktop(1120, 672) && desktop(1200, 720));
    static_assert(!desktop(1000, 601) && !desktop(1024, 600) && !desktop(0, 0));
    static_assert(!reached(0xffffffffu, 0) && reached(0, 0xffffffffu) && reached(3, 3));
    Registers host;
    unsigned elapsed = 0;
    auto delay = [&](unsigned us) { elapsed += us; };
    assert(!start_host(host, delay));
    assert(elapsed >= 20000 && host.rd32(4) == 0);
    host.wr32(0xb0, 1);
    assert(start_host(host, delay));
    assert(host.rd32(0x34) == 1 && host.rd32(0x50) == 2934);
    assert(host.rd32(0x4c) == 135 && host.rd32(0x48) == 6);
    assert(host.rd32(0x60) == 480 && host.rd32(0x58) == 22);
    unsigned ms = 0;
    auto sleep = [&](unsigned n) { ms += n; };
    assert(!configure_bridge(host, delay, sleep)); // data lane never stopped
    host.wr32(0xb0, 0x11);
    assert(!configure_bridge(host, delay, sleep)); // command FIFO stuck
    assert(!ms);
    host.wr32(0x74, 5);
    host.writes.clear();
    assert(configure_bridge(host, delay, sleep));
    assert(ms == 200 && host.writes.size() == 15 * 3);
    for (unsigned i = 0; i < host.writes.size(); i += 3) {
        assert(host.writes[i].first == 0x70 && host.writes[i + 1].first == 0x70);
        assert(host.writes[i + 2] == std::make_pair(0x6cu, 0x629u));
    }
    assert(host.writes[0].second == 0x30210);
    assert(host.writes[30].second == 0x03200428 && host.writes[31].second == 131);
    assert(host.writes[42].second == 0x10204);

    Registers dma;
    configure_dma(dma);
    assert(dma.rd32(0x18) == (799u << 16 | 479u));
    assert(dma.rd32(0x20) == (46u << 16 | 23u));
    assert(dma.rd32(0x24) == (130u << 16 | 6u));
    assert(dma.rd32(0x34) == 0x30000 && dma.rd32(4) == 0x23);
    assert(!dma.rd32(0x10) && !dma.rd32(0x40));
    queue(dma, 0x1234560000ull);
    assert(dma.rd32(0x14) == 3200 && dma.rd32(0x40) == 0x12);
    assert(dma.writes.back() == std::make_pair(0x10u, 0x34560000u));
}
