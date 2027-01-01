// SPDX-License-Identifier: MIT
#include "header_config.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

// Arguments: file:card/reserved pins/pins with two owners/amplifier
int main(int argc, char **argv) {
    using namespace pectin;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const auto colon = argument.rfind(':');
        auto *file = std::fopen(argument.substr(0, colon).c_str(), "rb");
        assert(file);
        std::vector<uint8_t> bytes(1 << 20);
        const size_t length = std::fread(bytes.data(), 1, bytes.size(), file);
        std::fclose(file);
        const auto c = header::discover({bytes.data(), static_cast<uint32_t>(length)}, false);
        char found[64];
        std::snprintf(found, sizeof(found), "%u/%x/%x/%s", static_cast<unsigned>(c.sound.kind), c.reserved, c.conflict,
                      c.sound.switched ? std::to_string(c.sound.amplifier).c_str() : "-");
        if (argument.substr(colon + 1) != found) {
            std::printf("%s: found %s\n", argument.c_str(), found);
            return 1;
        }
    }
}
