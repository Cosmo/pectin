#pragma once
#include "pcie.hpp"

namespace pectin {
struct IOLock;
}

namespace pectin::rp1 {

namespace pci {
constexpr uint32_t defaultBuses = 0x10100;
constexpr unsigned commandStatus = 0x04, bar0 = 0x10, bar1 = 0x14, capabilities = 0x34;
constexpr uint32_t barAddress = ~15u, hasCapabilities = 1u << 20;
constexpr unsigned msixId = 0x11, msixTable = 0x04;
constexpr uint32_t msixEnabled = 1u << 31, msixFunctionMask = 1u << 30;
constexpr uint32_t msixSizeMask = 0x7ff;
} // namespace pci

// PCI matching and BSD root discovery can run concurrently. Hold the
// configuration lock during selector changes. Firmware may have left the
// secondary bus unnumbered. Restore both selectors after configuration cycles.
template <class Registers> struct Access {
    Registers &host;
    const uint32_t buses, index;
    explicit Access(Registers &h)
        : host(h), buses(h.rd32(platform::kPcieBusNumbers)), index(h.rd32(platform::kPcieExtCfgIndex)) {
        if (!buses) host.wr32(platform::kPcieBusNumbers, pci::defaultBuses);
        const auto bus = buses ? (buses >> 8) & 255 : 1;
        host.wr32(platform::kPcieExtCfgIndex, bus << 20);
    }
    ~Access() {
        host.wr32(platform::kPcieExtCfgIndex, index);
        if (!buses) host.wr32(platform::kPcieBusNumbers, 0);
    }
    uint32_t read(unsigned off) { return host.rd32(platform::kPcieExtCfgData + off); }
    void write(unsigned off, uint32_t value) { host.wr32(platform::kPcieExtCfgData + off, value); }
    bool ready() { return read(0) == 0x00011de4 && (read(pci::commandStatus) & 6) == 6; }
    unsigned msix() {
        if (!ready() || !(read(pci::commandStatus) & pci::hasCapabilities)) return 0;
        unsigned p = read(pci::capabilities) & 0xfc;
        for (unsigned n = 0; p >= 64 && n < 48; ++n) {
            const auto v = read(p);
            if ((v & 0xff) == pci::msixId) return p;
            p = (v >> 8) & 0xfc;
        }
        return 0;
    }
};

struct Endpoint {
    uint64_t base;
    uint32_t id, classRevision, subsystem;
    uint16_t link;
};

// Stage 1 publishes arm-io offsets relative to its 64 GiB aperture.
// The peripheral BAR spans 4 MiB and the two USB hosts occupy its upper half.
struct BootPorts {
    uint64_t uart, usb;
};
constexpr BootPorts boot_ports(uint64_t base) {
    constexpr uint64_t origin = 1ull << 36;
    if (base < origin || base >= 2 * origin || (base & 0x3fffff)) return {};
    return {base + 0x30000, base - origin + 0x200000};
}

IOLock *configuration_lock() noexcept;
Endpoint acquire() noexcept;

constexpr uint64_t peripheralSize = 0x400000;

template <class Registers> uint64_t peripheral_base(Access<Registers> &device) {
    const auto bar = device.read(pci::bar1);
    if ((bar & 7) || ((bar & pci::barAddress) & (peripheralSize - 1))) return 0;
    const auto base = platform::pcie::outbound(device.host, bar & pci::barAddress, peripheralSize);
    return base & (peripheralSize - 1) ? 0 : base;
}

template <class Registers> Endpoint discover(Registers &host) {
    if ((host.rd32(platform::kPcieMiscPcieStatus) & platform::kPcieLinkReady) != platform::kPcieLinkReady)
        return {};
    if (!platform::pcie::valid_buses(host.rd32(platform::kPcieBusNumbers))) return {};
    Access device(host);
    if (!device.ready()) return {};

    const auto base = peripheral_base(device);
    if (!base) return {};
    const auto identity = device.read(8);
    if (identity == UINT32_MAX) return {};
    return {base, device.read(0), identity, device.read(0x2c),
            uint16_t(host.rd32(0xbc) >> 16)};
}
} // namespace pectin::rp1
