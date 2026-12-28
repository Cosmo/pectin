#include "dsi_tree.hpp"
#include "rp1_qos.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace pectin;

struct Host {
    uint32_t regs[0x4200 / 4]{};
    unsigned writes = 0;
    uint32_t rd32(unsigned offset) const {
        assert(offset % 4 == 0 && offset < sizeof(regs));
        return regs[offset / 4];
    }
    void wr32(unsigned offset, uint32_t value) {
        assert(offset % 4 == 0 && offset < sizeof(regs));
        regs[offset / 4] = value;
        ++writes;
    }
};

static void priorities(uint32_t map) {
    Host host;
    assert(!rp1::enable_priorities(host, map) && !host.writes);
    host.regs[platform::kPcieMiscPcieStatus / 4] = platform::kPcieLinkReady;
    host.regs[0x416c / 4] = 0xcf;
    host.regs[0x40a0 / 4] = 0x84;
    host.regs[0xa20 / 4] = 0x20;
    assert(!rp1::enable_priorities(host, 0) && !host.writes);
    assert(rp1::enable_priorities(host, map));
    assert(host.rd32(0x4168) == map && host.rd32(0x4164) == map);
    assert(host.rd32(0x416c) == 0x384f && host.rd32(0x40a0) == 0xa4);
    assert(host.rd32(0xa20) == 0x70020 && host.writes == 5);
}

int main(int argc, char **argv) {
    assert(argc == 8);
    for (int i = 1; i < argc; ++i) {
        auto *file = fopen(argv[i], "rb");
        assert(file);
        std::vector<uint8_t> data(1 << 20);
        const auto size = fread(data.data(), 1, data.size(), file);
        fclose(file);
        firmware::Tree tree(data.data(), size);
        const auto ports = header::discover(tree, false);
        const auto c = dsi::discover(tree, ports);
        assert(c.reserved == (i != 1));
        assert(c.panel == (i != 1 && i != 5));
        if (i >= 2 && i <= 4) {
            assert(c.vdm_qos == 0xbbaa9888);
            priorities(c.vdm_qos);
        } else assert(!c.vdm_qos);
        assert(c.touch == (i == 2 || i == 3 || i >= 6));
        if (c.panel) assert(c.bus_clock == 200000000);
        if (c.touch) assert(c.invert_x == (i != 3) && c.invert_y == (i != 3) && !c.swap_xy);
        auto unavailable = ports;
        unavailable.interruptMap = false;
        assert(!dsi::discover(tree, unavailable).panel);
        assert(!dsi::discover({data.data(), uint32_t(size - 1)}, ports).panel);
    }
}
