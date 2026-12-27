#include "dsi_touch.hpp"
#include <cassert>

using namespace pectin::dsi;

static void add(Report &report, unsigned id, unsigned x, unsigned y, unsigned event = 2) {
    assert(report.data[0] < 2);
    auto *p = report.data + 1 + 6 * report.data[0]++;
    p[0] = uint8_t((event << 6) | (x >> 8));
    p[1] = uint8_t(x);
    p[2] = uint8_t((id << 4) | (y >> 8));
    p[3] = uint8_t(y);
}

int main() {
    Report up{}, corner{}, drag{}, other{}, lift{};
    add(corner, 4, 0, 479, 0);
    add(drag, 7, 25, 36);
    add(drag, 4, 799, 0);
    add(other, 7, 25, 36);
    add(lift, 4, 799, 0, 1);

    Touch t{false, false, false};
    unsigned events = 0;
    Pointer last{};
    bool accept = true;
    auto send = [&](Pointer p, bool previous) {
        assert(last.down == previous);
        if (!accept) return false;
        last = p;
        ++events;
        return true;
    };
    t.sample(&corner, send); // stale data at power on
    t.sample(&up, send);
    assert(!events);
    accept = false;
    t.sample(&corner, send);
    assert(!t.pointer.down);
    accept = true;
    t.sample(&corner, send);
    t.sample(&corner, send);
    assert(events == 1 && last.down && !last.x && last.y == 65536);
    t.sample(&drag, send);
    assert(events == 2 && last.down && last.x == 65536 && !last.y);
    t.sample(&other, send); // release at the old position
    t.sample(&other, send);
    assert(events == 3 && !last.down && last.x == 65536 && !last.y);
    t.sample(&up, send);
    t.sample(&corner, send);
    t.sample(&lift, send);
    assert(events == 5 && !last.down && last.y == 65536);
    t.sample(&up, send);
    t.sample(&corner, send);
    t.sample(nullptr, send);
    t.sample(nullptr, send);
    assert(events == 6 && last.down);
    t.sample(&corner, send); // a good frame resets the failure count
    t.sample(nullptr, send);
    t.sample(nullptr, send);
    accept = false;
    t.sample(nullptr, send);
    assert(events == 6 && last.down);
    accept = true;
    t.sample(&corner, send); // retry a failed release even if the ID reappears
    assert(events == 7 && !last.down);

    t.sample(&up, send);
    Report bad{};
    add(bad, 0, 800, 0);
    t.sample(&bad, send);
    bad = {};
    add(bad, 0, 0, 480);
    t.sample(&bad, send);
    t.sample(&up, send);
    bad = {};
    add(bad, 15, 0, 0);
    t.sample(&bad, send);
    bad = {};
    add(bad, 0, 0, 0, 3);
    t.sample(&bad, send);
    bad.data[0] = 15;
    t.sample(&bad, send);
    assert(events == 7);
    for (unsigned flags = 0; flags < 8; ++flags) {
        Touch rotated{bool(flags & 1), bool(flags & 2), bool(flags & 4)};
        rotated.sample(&up, send);
        rotated.sample(&corner, send);
        const int x = (flags & 1) ? 65536 : 0;
        const int y = (flags & 2) ? 0 : 65536;
        assert(last.down && last.x == ((flags & 4) ? y : x) && last.y == ((flags & 4) ? x : y));
        rotated.sample(&up, send);
        assert(!last.down);
    }
}
