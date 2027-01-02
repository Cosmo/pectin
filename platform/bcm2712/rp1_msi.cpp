#include "header_config.hpp"
#include "platform.hpp"
#include "rp1.hpp"
#include "rp1_endpoint.hpp"
#include "rp1_msi.hpp"

namespace pectin::rp1::msi {
namespace {
constexpr unsigned tableSize = 0x1000, apbsOffset = 0x108000;
constexpr uint64_t spiRelaySet = 0x77770008;
constinit MmioRegion bridge, table, mip;
unsigned count;
uint64_t active;
uint64_t window;
} // namespace

bool prepare(uint64_t base) {
    auto *lock = configuration_lock();
    if (!base || !lock) return false;
    platform::ScopedIoLock held(lock);
    if (count) return window == base;
    MmioRegion host;
    if (!host.map(platform::kPcie2RcBase, 0x10000) ||
        (host.rd32(platform::kPcieMiscPcieStatus) & platform::kPcieLinkReady) != platform::kPcieLinkReady)
        return false;
    if (!platform::pcie::valid_buses(host.rd32(platform::kPcieBusNumbers))) return false;
    rp1::Access endpoint(host);
    const auto cap = endpoint.msix();
    if (!cap || cap > 0xf4) return false;
    const auto control = endpoint.read(cap);
    if ((control & (pci::msixEnabled | pci::msixFunctionMask)) || endpoint.read(cap + pci::msixTable))
        return false;
    const unsigned entries = ((control >> 16) & pci::msixSizeMask) + 1;
    // RP1 advertises its table at offset zero in BAR0. BAR0 and BAR1
    // are assigned independently, including on a firmware-numbered bus.
    const auto bar = endpoint.read(pci::bar0);
    const auto address = bar & pci::barAddress;
    if (entries <= header::source(5) || entries > vectorCount || (bar & 7) ||
        (address & (tableSize - 1)) || peripheral_base(endpoint) != base) return false;
    const auto pa = platform::pcie::outbound(host, address, tableSize);
    if (!pa || (pa < base + peripheralSize && base < pa + tableSize) ||
        !table.map(pa, tableSize) || !bridge.map(base + apbsOffset, 0x1000) ||
        !mip.map(mipBase, mipSize))
        return false;
    for (unsigned i = 0; i < entries; ++i)
        if (bridge.rd32(apbs::config(i)) & apbs::enable) return false;
    if (!map_message_window(host)) return false;
    for (unsigned i = 0; i < entries; ++i) table.wr32(msix::control(i), msix::masked);
    if (!(table.rd32(msix::control(0)) & msix::masked)) return false;
    endpoint.write(cap, endpoint.read(cap) | pci::msixEnabled);
    if (!(endpoint.read(cap) & pci::msixEnabled)) return false;
    window = base;
    count = entries;
    if (auto *device = provider()) kpi_IORegistryEntry_setPropBool(device, "IOPCIMSIMode", true);
    return true;
}

bool enabled() {
    auto *lock = configuration_lock();
    if (!lock) return false;
    platform::ScopedIoLock held(lock);
    return count != 0;
}

bool route(unsigned line, unsigned vector, Trigger trigger, unsigned lines) {
    auto *lock = configuration_lock();
    if (!lock) return false;
    platform::ScopedIoLock held(lock);
    if (line >= count || vector >= vectorCount || (active & (1ull << vector))) return false;
    const auto relay = [vector](bool enabled) {
        register uint64_t call __asm__("x0") = spiRelaySet;
        register uint64_t id __asm__("x1") = intid(vector);
        register uint64_t on __asm__("x2") = enabled;
        __asm__ volatile("hvc #0" : "+r"(call) : "r"(id), "r"(on) : "memory");
        return call == 0;
    };
    if (!relay(true)) return false;
    if (!program(table, bridge, mip, count, line, vector, trigger, lines)) {
        relay(false);
        return false;
    }
    active |= 1ull << vector;
    return true;
}

struct Routes { uint32_t words[5 * vectorCount]; };

Routes *allocate_routes() { return static_cast<Routes *>(kpi_IOMallocData(sizeof(Routes))); }
void save(Routes &routes) { read_routes(table, bridge, count, routes.words); }
void restore(const Routes &routes) { write_routes(table, bridge, count, routes.words); }

void acknowledge(unsigned line) { bridge.wr32(apbs::set + apbs::config(line), apbs::iack); }
} // namespace pectin::rp1::msi
