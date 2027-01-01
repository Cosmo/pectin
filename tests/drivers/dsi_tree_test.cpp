#include "dsi_tree.hpp"
#include "rp1_qos.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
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

// Each argument is a tree and what to find in it: a digit per port that belongs to a display, then "-" or the panel.
int main(int argc, char **argv) {
    assert(argc > 1);
    for (int i = 1; i < argc; ++i) {
        char *want = strrchr(argv[i], ':');
        assert(want);
        *want++ = 0;
        auto *file = fopen(argv[i], "rb");
        assert(file);
        std::vector<uint8_t> data(1 << 20);
        const auto size = fread(data.data(), 1, data.size(), file);
        fclose(file);
        const firmware::Tree tree(data.data(), uint32_t(size));
        const auto ports = header::discover(tree, false);
        const auto c = dsi::discover(tree, ports);
        const auto &p = c.panel;
        char got[128];
        int n = snprintf(got, sizeof(got), "%d%d", c.reserved[0], c.reserved[1]);
        if (!c.connected) snprintf(got + n, sizeof(got) - n, "-");
        else snprintf(got + n, sizeof(got) - n, "/%u/%u/%u/%u%u%u%u%u/%ux%u@%u/%ux%u/%x", p.port, p.lanes, bits(p.format),
                      p.sync_pulses, p.burst, p.low_power, p.no_eot, p.pause_clock, p.x.total(), p.y.total(), p.pixel_hz,
                      p.width_mm, p.height_mm, c.vdm_qos);
        if (strcmp(got, want)) {
            fprintf(stderr, "%s: %s, expected %s\n", argv[i], got, want);
            return 1;
        }
        if (c.vdm_qos) priorities(c.vdm_qos);
        if (c.connected) {
            assert(c.pll_sys == 200000000);
            auto unavailable = ports;
            unavailable.interruptMap = false;
            const auto without = dsi::discover(tree, unavailable);
            assert(!without.connected && without.reserved[p.port]);
        }
        assert(!dsi::discover({data.data(), uint32_t(size - 1)}, ports).connected);
    }
}
