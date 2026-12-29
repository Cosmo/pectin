#include "dwc2.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

using namespace pectin::usb;
namespace reg = dwc2::reg;
namespace bit = dwc2::bit;
using dwc2::in;
using Bytes = std::vector<uint8_t>;

namespace {
struct Request {
    Request *next{};
    uint64_t length{};
    uint64_t actual{};
    Bytes data;
    int result = -1;
    explicit Request(size_t n, uint8_t seed = 0) : length(n), data(n) {
        for (size_t i = 0; i < n; ++i) data[i] = static_cast<uint8_t>(seed + i * 7 + i / 256);
    }
};

// The controller as seen from its registers, with a host on the other side.
struct Device {
    static constexpr uint32_t address = 0x3f000000;
    std::vector<uint8_t> memory = std::vector<uint8_t>(dwc2::memory_bytes);
    uint32_t data[0x1000 / 4]{};
    uint32_t stuck{}; // bits of the reset register that never settle
    unsigned flushes{}, slept{};

    explicit Device(uint32_t id = 0x4f54280a) {
        at(reg::id) = id;
        at(reg::hardware2) = 0x228ddd50; // Raspberry Pi 4
        at(reg::hardware3) = 0x0ff000e8;
        at(reg::hardware4) = 0x1ff00020;
        at(reg::reset) = bit::idle;
        at(reg::events) = bit::host_mode;
    }
    uint32_t &at(uint32_t offset) {
        assert(offset < sizeof data && !(offset & 3));
        return data[offset / 4];
    }
    uint32_t &ep(uint8_t a, uint32_t field) { return at(reg::endpoint(a) + field); }

    uint32_t rd32(uint32_t offset) {
        if (offset == reg::endpoints) {
            uint32_t value = 0;
            for (unsigned n = 0; n < 8; ++n) {
                if (ep(uint8_t(n | in), reg::ep_events) & at(reg::in_mask)) value |= 1u << n;
                if (ep(uint8_t(n), reg::ep_events) & at(reg::out_mask)) value |= 1u << 16 << n;
            }
            return value;
        }
        if (offset == reg::events) {
            const uint32_t waiting = rd32(reg::endpoints) & at(reg::endpoint_mask);
            return at(offset) | (waiting & 0xffff ? bit::in_event : 0) | (waiting >> 16 ? bit::out_event : 0);
        }
        return at(offset);
    }
    void wr32(uint32_t offset, uint32_t value) {
        auto &r = at(offset);
        const bool endpoint = offset >= 0x900 && offset < 0xd00;
        if (offset == reg::otg_events || (endpoint && (offset & 31) == reg::ep_events)) {
            r &= ~value;
        } else if (offset == reg::events) {
            r &= ~(value & ~bit::host_mode);
        } else if (offset == reg::reset) {
            if (value & bit::core_reset && !(r & bit::core_reset)) {
                memset(data + 0x800 / 4, 0, sizeof data - 0x800);
                at(reg::mask) = 0;
            }
            if (value & bit::flush_transmit) ++flushes;
            const bool manual = (at(reg::id) & 0xffff) >= 0x420a;
            uint32_t next = bit::idle | (manual && value & bit::core_reset ? bit::core_reset | bit::reset_done : 0);
            r = (next & ~stuck) | (stuck & ~bit::idle);
        } else if (offset == reg::usb) {
            r = value;
            if (value & bit::force_device) at(reg::events) &= ~bit::host_mode;
        } else if (offset == reg::control) {
            if (value & bit::set_out_nak) at(reg::events) |= bit::out_nak;
            if (value & bit::clear_out_nak) at(reg::events) &= ~bit::out_nak;
            r = value & ~(bit::set_out_nak | bit::clear_out_nak);
        } else if (endpoint && (offset & 31) == reg::ep_control) {
            const uint8_t a = uint8_t(((offset - 0x900) / 0x20) & 15) | (offset < 0xb00 ? in : 0);
            uint32_t next = value & ~(bit::clear_nak | bit::set_nak | bit::data0 | bit::disable);
            if (value & bit::data0) toggles.push_back(a);
            if (value & bit::clear_nak) next &= ~bit::nak_status;
            if (value & bit::set_nak) {
                next |= bit::nak_status;
                if (a & in) ep(a, reg::ep_events) |= bit::nak_effective;
            }
            if (value & bit::disable) {
                assert(r & bit::enable && next & bit::nak_status);
                assert(a & in || at(reg::events) & bit::out_nak);
                next &= ~bit::enable;
                ep(a, reg::ep_events) |= bit::disabled;
            }
            r = next;
        } else {
            r = value;
        }
    }
    void barrier() {}
    void delay(unsigned) {}
    void sleep(unsigned ms) { slept += ms; }

    uint8_t *dma(uint8_t a, uint32_t bytes) {
        const uint32_t offset = ep(a, reg::ep_dma) - address;
        assert(offset <= memory.size() && bytes <= memory.size() - offset && !(offset & 3));
        return memory.data() + offset;
    }

    std::vector<uint8_t> toggles;

    // The host's side of the cable
    bool ready(uint8_t a) {
        const uint32_t c = ep(a, reg::ep_control);
        return c & bit::enable && !(c & (bit::nak_status | bit::stall));
    }
    Bytes read(uint8_t n) { // one whole transfer
        const uint8_t a = n | in;
        assert(ready(a));
        const uint32_t size = ep(a, reg::ep_size), bytes = size & 0x7ffff, packets = (size >> 19) & 1023;
        const uint32_t packet = n ? ep(a, reg::ep_control) & 2047 : 64;
        assert(packets == (bytes ? (bytes + packet - 1) / packet : 1));
        const auto *from = dma(a, bytes);
        Bytes got(from, from + bytes);
        ep(a, reg::ep_size) = 0;
        ep(a, reg::ep_control) = (ep(a, reg::ep_control) & ~bit::enable) | bit::nak_status;
        ep(a, reg::ep_events) |= bit::complete;
        return got;
    }
    void write(uint8_t n, const Bytes &sent) { // ends with a short packet or when the transfer is full
        assert(ready(n));
        auto &size = ep(n, reg::ep_size);
        const uint32_t room = n ? size & 0x7ffff : 64;
        assert(sent.size() <= room);
        std::copy(sent.begin(), sent.end(), dma(n, uint32_t(sent.size())));
        ep(n, reg::ep_dma) += uint32_t(sent.size());
        size -= uint32_t(sent.size());
        ep(n, reg::ep_control) = (ep(n, reg::ep_control) & ~bit::enable) | bit::nak_status;
        ep(n, reg::ep_events) |= bit::complete;
    }
    void setup(const Bytes &packet) {
        assert(packet.size() == 8 && ep(0, reg::ep_control) & bit::enable);
        memcpy(dma(0, 8), packet.data(), 8);
        ep(0, reg::ep_dma) += 8;
        for (uint8_t a : {uint8_t(0), in})
            ep(a, reg::ep_control) = (ep(a, reg::ep_control) & ~bit::stall) | bit::nak_status;
        ep(0, reg::ep_control) &= ~bit::enable;
        ep(0, reg::ep_events) |= bit::setup;
    }
};

struct Client {
    std::vector<std::string> log;
    std::vector<Bytes> setups, controls;
    std::vector<Request *> finished;
    std::deque<std::pair<uint8_t, Request *>> resubmit;
    dwc2::Controller<Device, Client, Request> *core{};

    void load(Request &r, uint32_t offset, uint8_t *to, uint32_t n) {
        assert(offset + n <= r.data.size());
        std::copy_n(r.data.begin() + offset, n, to);
    }
    void store(Request &r, const uint8_t *from, uint32_t n) {
        assert(n <= r.length);
        r.data.assign(from, from + n);
    }
    void finish(Request &r, dwc2::Result result) {
        assert(r.result == -1);
        r.result = int(result);
        finished.push_back(&r);
        if (resubmit.empty()) return;
        const auto [address, next] = resubmit.front();
        resubmit.pop_front();
        assert(core->submit(address, *next));
    }
    void bus_reset() { log.push_back("reset"); }
    void unplugged() { log.push_back("unplugged"); }
    void enumerated(dwc2::Speed s) { log.push_back(s == dwc2::Speed::high ? "high" : "full"); }
    void idle(bool on) { log.push_back(on ? "suspend" : "resume"); }
    void failed(uint8_t) { log.push_back("failed"); }
    void setup(const uint8_t *p) { setups.emplace_back(p, p + 8); }
    void control(const uint8_t *p, uint32_t n) { controls.emplace_back(p, p + n); }
};

struct Port {
    Device io;
    Client client;
    dwc2::Controller<Device, Client, Request> core;
    explicit Port(uint32_t id = 0x4f54280a)
        : io(id), core(io, client, dwc2::probe(io), {io.memory.data(), Device::address}) {
        client.core = &core;
        assert(core.start());
        assert(io.at(reg::control) & bit::disconnect);
        core.connect();
        assert(!(io.at(reg::control) & bit::disconnect) && io.at(reg::ahb) == 0x31);
    }
    void serve() {
        for (unsigned i = 0; core.pending(); ++i) {
            assert(i < 8);
            core.service();
        }
    }
    void reset(unsigned speed = 0) {
        io.at(reg::events) |= bit::bus_reset;
        serve();
        io.at(reg::status) = speed << 1;
        io.at(reg::events) |= bit::enumerated;
        serve();
    }
    void network(uint32_t packet = 512) {
        assert(core.activate(1 | in, dwc2::Type::interrupt, 16));
        assert(core.activate(2 | in, dwc2::Type::bulk, packet));
        assert(core.activate(1, dwc2::Type::bulk, packet));
    }
};

void hardware() {
    Device io;
    const auto pi4 = dwc2::probe(io);
    assert(pi4.usable && pi4.endpoints == 7 && pi4.fifo_words == 4080 && !pi4.wide_phy);
    // FIFOs follow each other, below the words that hold the DMA addresses.
    assert(pi4.receive_words() == 546 && pi4.transmit_start(0) == 546 && pi4.transmit_start(1) == 562);
    assert(pi4.transmit_start(8) == 562 + 7 * 256 && pi4.transmit_start(8) <= pi4.dma_words());
    const auto refused = [](uint32_t offset, uint32_t value) {
        Device other;
        other.at(offset) = value;
        return !dwc2::probe(other).usable;
    };
    assert(refused(reg::id, 0) && refused(reg::id, 0x55310000));
    assert(refused(reg::hardware2, 0x228ddd48));  // external DMA
    assert(refused(reg::hardware2, 0x228ddd10));  // no UTMI+
    assert(refused(reg::hardware3, 0x0ff000e4));  // transfers below 32 KB
    assert(refused(reg::hardware3, 0x0ff000d8));  // fewer packets than 32 KB can need
    assert(refused(reg::hardware3, 0x080000e8));  // too little FIFO memory
    assert(refused(reg::hardware4, 0x1df00020));  // shared FIFO
    assert(refused(reg::hardware4, 0x05f00020 | 1u << 25)); // one endpoint
}

void start() {
    for (const uint32_t id : {0x4f54280au, 0x4f54420au}) {
        Port port(id);
        auto &io = port.io;
        assert((io.at(reg::usb) & (bit::force_device | bit::force_host | bit::turnaround | bit::wide_phy)) ==
               (bit::force_device | 9u << 10));
        assert(io.at(reg::receive_fifo) == 546 && io.at(reg::transmit_fifo(0)) == (16u << 16 | 546));
        assert(io.at(reg::transmit_fifo(7)) == (256u << 16 | (562 + 6 * 256)));
        assert(io.at(reg::fifo_info) == (4064u << 16 | 4064));
        assert(!(io.at(reg::reset) & bit::core_reset));
        port.core.disconnect();
        assert(io.at(reg::control) & bit::disconnect && !(io.at(reg::ahb) & 1) && !port.core.pending());
    }
    Device wide;
    wide.at(reg::hardware4) |= 1u << 14;
    Client client;
    dwc2::Controller<Device, Client, Request> core(wide, client, dwc2::probe(wide), {wide.memory.data(), 0});
    assert(core.start());
    assert((wide.at(reg::usb) & (bit::wide_phy | bit::turnaround)) == (bit::wide_phy | 5u << 10));

    for (const uint32_t stuck : {bit::idle, bit::core_reset}) {
        Device broken;
        broken.stuck = stuck;
        if (stuck == bit::idle) broken.at(reg::reset) = 0;
        dwc2::Controller<Device, Client, Request> other(broken, client, dwc2::probe(broken), {});
        assert(!other.start() && broken.slept == 100);
    }
}

void bus() {
    Port port;
    auto &log = port.client.log;
    port.reset();
    port.core.set_address(42);
    assert((port.io.at(reg::config) & bit::address) == 42u << 4);
    port.reset(1);
    assert(!(port.io.at(reg::config) & bit::address));
    port.io.at(reg::status) |= 1;
    port.io.at(reg::events) |= bit::suspend;
    port.serve();
    port.io.at(reg::status) &= ~1u;
    port.io.at(reg::events) |= bit::wakeup;
    port.serve();
    port.io.at(reg::otg_events) = bit::session_end;
    port.io.at(reg::events) |= bit::otg_event;
    port.core.service();
    assert(!port.io.at(reg::otg_events));
    assert((log == std::vector<std::string>{"reset", "high", "reset", "full", "suspend", "resume", "unplugged"}));
    port.io.at(reg::otg) = 0;
    assert(!port.core.session_valid());
    port.io.at(reg::otg) = bit::session_valid;
    assert(port.core.session_valid());
}

void control() {
    Port port;
    auto &[io, client, core] = port;
    port.reset();
    const Bytes get{0x80, 6, 0, 1, 0, 0, 200, 0};

    // Read 150 bytes: three packets, then the host's empty one.
    io.setup(get);
    port.serve();
    assert(client.setups.back() == get && !io.ready(0));
    Request descriptor(150);
    assert(core.submit(in, descriptor));
    Bytes got;
    for (const size_t n : {64u, 64u, 22u}) {
        const auto part = io.read(0);
        assert(part.size() == n && descriptor.result == -1);
        got.insert(got.end(), part.begin(), part.end());
        port.serve();
    }
    assert(got == descriptor.data && descriptor.result == 0 && descriptor.actual == 150);
    core.expect_control();
    io.write(0, {});
    port.serve();
    assert(client.controls.size() == 1 && client.controls.back().empty() && !io.ready(0));

    // Write 100 bytes, then the device's empty packet.
    io.setup({0x21, 0x40, 0, 0, 0, 0, 100, 0});
    port.serve();
    const Request sent(100, 3);
    core.expect_control();
    io.write(0, Bytes(sent.data.begin(), sent.data.begin() + 64));
    port.serve();
    core.expect_control();
    io.write(0, Bytes(sent.data.begin() + 64, sent.data.end()));
    port.serve();
    got = client.controls[1];
    got.insert(got.end(), client.controls[2].begin(), client.controls[2].end());
    assert(got == sent.data);
    Request status(0);
    assert(core.submit(in, status) && io.read(0).empty());
    port.serve();
    assert(status.result == 0);

    // The host gives up and starts over while data is on its way in either direction.
    Request late(64);
    io.setup(get);
    port.serve();
    assert(core.submit(in, late));
    io.setup({0, 5, 9, 0, 0, 0, 0, 0});
    port.serve();
    assert(client.setups.back()[1] == 5);
    core.abort(in);
    assert(late.result == int(dwc2::Result::aborted) && !(io.ep(in, 0) & bit::enable));
    core.expect_control();
    io.setup(get);
    io.ep(0, reg::ep_events) |= bit::complete;
    port.serve();
    assert(client.setups.back() == get && client.controls.size() == 3);

    // A stalled request ends with the next setup packet.
    core.stall(in, true);
    core.stall(0, true);
    assert(core.stalled(in) && core.stalled(0));
    io.setup(get);
    port.serve();
    assert(!core.stalled(in) && client.setups.size() == 6);

    // Three setup packets in a row: the last one counts.
    memcpy(io.dma(0, 24), Bytes(16, 0xee).data(), 16);
    io.ep(0, reg::ep_dma) += 16;
    io.setup({0, 9, 1, 0, 0, 0, 0, 0});
    port.serve();
    assert(client.setups.size() == 7 && client.setups.back()[1] == 9);
    assert(io.ep(0, reg::ep_size) == (3u << 29 | 1u << 19 | 24)); // ready for three more
    core.expect_control();
    io.ep(0, reg::ep_size) = 0;
    core.expect_control();
    assert(!io.ep(0, reg::ep_size)); // already waiting for the packet
}

void transfers() {
    Port port;
    auto &[io, client, core] = port;
    port.reset();
    port.network();
    assert(!core.activate(3 | in, dwc2::Type::bulk, 512) && !core.activate(2, dwc2::Type::interrupt, 16));
    assert(!core.activate(8, dwc2::Type::bulk, 512) && !core.activate(3 | in, dwc2::Type::isochronous, 64));

    // To the host: several requests at once, in order, with short, full, empty and split transfers.
    Request out[] = {Request(1), Request(512), Request(0), Request(32764), Request(40000), Request(32768)};
    for (auto &r : out) assert(core.submit(2 | in, r));
    for (auto &r : out) {
        Bytes got;
        do {
            const auto part = io.read(2);
            got.insert(got.end(), part.begin(), part.end());
            assert(r.result == -1);
            port.serve();
        } while (got.size() < r.length);
        assert(got == r.data && r.result == 0 && r.actual == r.length);
    }
    assert(!io.ready(2 | in));
    Request notice(8);
    assert(core.submit(1 | in, notice) && io.ep(1 | in, reg::ep_size) >> 29 == 1);
    assert(io.read(1) == notice.data);
    port.serve();
    assert(notice.result == 0);

    // From the host. The next buffer is on before the data of the last one is copied.
    Request a(32764), b(1024), c(512), d(100), e(600);
    for (auto *r : {&a, &b, &c, &d}) assert(core.submit(1, *r));
    assert((io.ep(1, reg::ep_size) & 0x7ffff) == 32768);
    const Request sent(32764, 9);
    io.write(1, sent.data);
    core.service();
    assert(io.ready(1) && a.result == 0 && a.actual == 32764 && a.data == sent.data);
    io.write(1, {});
    port.serve();
    assert(b.result == 0 && b.actual == 0);
    io.write(1, Bytes(512, 5));
    port.serve();
    assert(c.result == 0 && c.actual == 512 && c.data == Bytes(512, 5));
    client.resubmit = {{uint8_t(1), &e}};
    io.write(1, Bytes(300, 6));
    port.serve();
    assert(d.result == int(dwc2::Result::overrun) && d.actual == 100);
    io.write(1, Bytes(550, 7));
    port.serve();
    assert(e.result == 0 && e.actual == 550);
    Request large(32769), nowhere(1);
    assert(!core.submit(1, large) && !core.submit(3, nowhere));

    core.stall(1, true);
    assert(core.stalled(1));
    io.toggles.clear();
    core.stall(1, false);
    core.reset_toggle(2 | in);
    assert(!core.stalled(1) && (io.toggles == std::vector<uint8_t>{1, 2 | in}));

    io.ep(2 | in, reg::ep_events) |= bit::bus_error;
    port.serve();
    assert(client.log.back() == "failed");
}

void aborts() {
    Port port;
    auto &[io, client, core] = port;
    port.reset(1);
    port.network(64);
    Request a(1000), b(2000), c(3000), d(500), e(500), again(10);
    for (auto *r : {&a, &b, &c}) assert(core.submit(2 | in, *r));
    for (auto *r : {&d, &e}) assert(core.submit(1, *r));
    client.resubmit = {{uint8_t(2 | in), &again}};
    core.abort(2 | in);
    assert((client.finished == std::vector<Request *>{&a, &b, &c}) && a.result == 1 && c.result == 1);
    assert(io.read(2) == again.data);
    port.serve();
    assert(again.result == 0 && d.result == -1);
    assert(core.deactivate(1) && d.result == 1 && e.result == 1 && !(io.at(reg::events) & bit::out_nak));
    assert(!core.deactivate(1) && !(io.ep(1, 0) & bit::active));

    // A bus reset in the middle of transfers, with one just complete, returns everything once.
    Request f(32768), g(32768), h(700);
    assert(core.activate(1, dwc2::Type::bulk, 64));
    assert(core.submit(2 | in, f) && core.submit(2 | in, g) && core.submit(1, h));
    io.read(2);
    port.reset();
    assert(f.result == 1 && g.result == 1 && h.result == 1 && !io.ready(1) && !io.ready(2 | in));
    port.network();
    Request fresh(5);
    assert(core.submit(2 | in, fresh) && io.read(2) == fresh.data);
    port.serve();
    assert(fresh.result == 0);

    Request last(5);
    assert(core.submit(1, last));
    core.disconnect();
    assert(last.result == 1);
}
} // namespace

int main() {
    hardware();
    start();
    bus();
    control();
    transfers();
    aborts();
    puts("PASS USB device controller: FIFO layout, control and bulk transfers, stall, abort, reset and speed");
}
