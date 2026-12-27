#include "dsi_tree.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace pectin;

int main(int argc, char **argv) {
    assert(argc == 6);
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
        assert(c.panel == (i >= 2 && i <= 4));
        assert(c.touch == (i == 2 || i == 3));
        if (c.panel) assert(c.bus_clock == 200000000);
        if (c.touch) assert(c.invert_x == (i == 2) && c.invert_y == (i == 2) && !c.swap_xy);
        auto unavailable = ports;
        unavailable.interruptMap = false;
        assert(!dsi::discover(tree, unavailable).panel);
        assert(!dsi::discover({data.data(), uint32_t(size - 1)}, ports).panel);
    }
}
