#include "rp1_dma.hpp"
#include "platform.hpp"
#include "rp1.hpp"
#include "rp1_msi.hpp"
#include "uart_log.hpp"

namespace pectin::rp1::dma {
namespace {

constexpr uint64_t kOffset = 0x188000;
constexpr uint64_t kResetUs = 1000, kStopUs = 50000;

struct Client {
    Handler handler;
    void *context;
};

struct Controller {
    MmioRegion io;
    IOSimpleLock *lock; // Between the interrupt and the channels
    Client clients[axi_dmac::kChannels];
    bool attempted, ready;
};
constinit Controller g{};

struct Guard {
    bool previous;
    Guard() noexcept : previous(kpi_ml_set_interrupts_enabled(false)) { kpi_IOSimpleLockLock(g.lock); }
    ~Guard() {
        kpi_IOSimpleLockUnlock(g.lock);
        (void)kpi_ml_set_interrupts_enabled(previous);
    }
};

void interrupt(OSObject *, void *, IOService *, int) {
    const uint64_t now = kpi_mach_absolute_time();
    kpi_IOSimpleLockLock(g.lock);
    const uint32_t pending = g.io.rd32(axi_dmac::kPending);
    for (unsigned n = 0; n < axi_dmac::kChannels; ++n) {
        if (!(pending & (1u << n))) continue;
        const uint32_t events = axi_dmac::take_events(g.io, n);
        if (events && g.clients[n].handler) g.clients[n].handler(g.clients[n].context, events, now);
    }
    (void)g.io.rd32(axi_dmac::kPending); // The line drops before RP1 watches it again.
    kpi_IOSimpleLockUnlock(g.lock);
    msi::acknowledge(msi::dma);
}

bool route_interrupt() noexcept {
    if (!msi::prepare(base())) return false;
    auto *entry = kpi_IOBSDRegistryEntryForDeviceTree("/arm-io/rp1-msi");
    auto *nub = entry ? static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry, "IOService")) : nullptr;
    constexpr int vector = msi::dmaVector;
    if (nub && !kpi_IOService_registerInterrupt(nub, vector, reinterpret_cast<OSObject *>(nub), interrupt, nullptr)) {
        if (!kpi_IOService_enableInterrupt(nub, vector)) {
            if (msi::route(msi::dma, vector, msi::Trigger::level)) return true; // The interrupt keeps the nub.
            kpi_IOService_disableInterrupt(nub, vector);
        }
        kpi_IOService_unregisterInterrupt(nub, vector);
    }
    if (entry) kpi_OSObject_release(reinterpret_cast<const OSObject *>(entry));
    return false;
}

bool open() noexcept {
    if (g.attempted) return g.ready;
    g.attempted = true;
    g.lock = kpi_IOSimpleLockAlloc();
    if (!g.lock || !base() || !g.io.map(base() + kOffset, 0x1000)) return false;
    axi_dmac::reset(g.io);
    if (!platform::wait_us_until(kResetUs, 1, [] { return axi_dmac::is_reset(g.io); })) return false;
    if (!route_interrupt()) return false;
    g.io.wr32(axi_dmac::kConfig, axi_dmac::kOn | axi_dmac::kInterruptsOn);
    return g.ready = true;
}

} // namespace

int take(Handler handler, void *context) noexcept {
    if (!open()) {
        klog("[pectin:dma] RP1's DMA controller is not available\n");
        return kNoChannel;
    }
    // From the last one down: the first two have the long bursts, for a driver that needs them.
    for (int n = axi_dmac::kChannels - 1; n >= 0; --n) {
        if (g.clients[n].handler) continue;
        const Guard guard;
        g.clients[n] = {handler, context};
        return n;
    }
    return kNoChannel;
}

void give_back(int channel) noexcept {
    if (channel == kNoChannel) return;
    const Guard guard;
    g.clients[channel] = {};
}

bool start(int channel, const axi_dmac::Device &device, uint64_t list) noexcept {
    platform::dsb_st(); // The list and the samples are in memory.
    return axi_dmac::start(g.io, static_cast<unsigned>(channel), device, list);
}

bool stop(int channel) noexcept {
    const auto n = static_cast<unsigned>(channel);
    {
        const Guard guard;
        axi_dmac::silence(g.io, n);
    }
    axi_dmac::stop(g.io, n);
    return platform::wait_us_until(kStopUs, 10, [n] { return !axi_dmac::running(g.io, n); });
}

uint32_t position(int channel, axi_dmac::Direction direction) noexcept {
    return axi_dmac::position(g.io, static_cast<unsigned>(channel), direction);
}

} // namespace pectin::rp1::dma
