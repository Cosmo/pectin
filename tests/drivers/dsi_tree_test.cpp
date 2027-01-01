#include "dsi_tree.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace pectin;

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
        else snprintf(got + n, sizeof(got) - n, "/%u/%u/%u/%u%u%u%u%u/%ux%u@%u/%ux%u", p.port, p.lanes, bits(p.format),
                      p.sync_pulses, p.burst, p.low_power, p.no_eot, p.pause_clock, p.x.total(), p.y.total(), p.pixel_hz,
                      p.width_mm, p.height_mm);
        if (strcmp(got, want)) {
            fprintf(stderr, "%s: %s, expected %s\n", argv[i], got, want);
            return 1;
        }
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
