#include "watchdog.hpp"
#include "vma2_kpi.hpp"
#include "watchdog_service.hpp"

namespace pectin::watchdog {
namespace {

Watchdog<MmioRegion> dog;
PlatformHaltFn next_halt;

void interrupt(OSObject *, void *, IOService *, int) noexcept {
    dog.tick(!never_started());
    enforce_checkins();
}

int halt(unsigned type) noexcept {
    constexpr unsigned kPanicBegin = 7;
    if (type == kPanicBegin) dog.last_refill();
    else dog.stop();
    return next_halt(type);
}

/* The end of /pram, through XNU's own mapping. It has already cleared the last panic log. */
void *marker_place() noexcept { return reinterpret_cast<void *>(kpi_gPanicBase + kpi_gPanicSize - kMarkerBytes); }

int64_t relay(bool enable) noexcept {
    register uint64_t x0 __asm__("x0") = 0x77770008ULL;
    register uint64_t x1 __asm__("x1") = kIntId;
    register uint64_t x2 __asm__("x2") = enable ? 1u : 0u;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2) : "memory");
    return static_cast<int64_t>(x0);
}

bool map_registers() noexcept {
    return (dog.power().valid() || dog.power().map(kPowerPhys, 0x28u)) &&
           (dog.timer().valid() || dog.timer().map(kTimerPhys, 0x1cu));
}

bool start_timer() noexcept {
    IORegistryEntry *entry = kpi_IOBSDRegistryEntryForDeviceTree("/arm-io/watchdog");
    if (!entry) return false;
    auto *nub = static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry, "IOService"));
    if (!nub || kpi_IOService_registerInterrupt(nub, 0, reinterpret_cast<OSObject *>(nub), interrupt, nullptr) !=
                    kIOReturnSuccess) {
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(entry));
        return false;
    }
    dog.schedule(1000u);
    if (kpi_IOService_enableInterrupt(nub, 0) == kIOReturnSuccess && relay(true) == 0) {
        for (unsigned ms = 0; ms < 100u && !dog.ticks(); ++ms) kpi_IOSleep(1u);
        if (dog.ticks()) return true;
    }
    (void)kpi_IOService_unregisterInterrupt(nub, 0);
    return false;
}

}  // namespace

void take_over(uint32_t open_timeout) noexcept {
    if (!map_registers() || !dog.running()) return;
    if (open_timeout) start_by(now_usec() + open_timeout * 1000000ull);
    if (!start_timer()) {
        klog("[pectin:watchdog] the firmware's countdown can't be refilled: the Pi restarts within 16 s\n");
        return;
    }
    dog.arm();
    dog.mark(marker_place());
    klog("[pectin:watchdog] on since the firmware started: macOS has %u s to start (0: no limit)\n", open_timeout);
}

void start() noexcept {
    if (next_halt) return;      /* XNU looks for the disk again if it can't mount it */
    /* The countdown starts only once the interrupt that refills it has arrived. */
    if (!kpi_PE_halt_restart || !map_registers() || (!dog.armed() && !start_timer())) {
        klog("[pectin:watchdog] off: the Pi won't restart by itself after a freeze\n");
        return;
    }
    /* XNU calls this pointer to restart or to turn off. */
    next_halt = kpi_PE_halt_restart;
    __atomic_store_n(&kpi_PE_halt_restart, halt, __ATOMIC_RELEASE);
    if (!dog.armed()) dog.arm();
    dog.mark(marker_place());
    klog("[pectin:watchdog] on: restarts the Pi 15 s after a freeze\n");
    publish_service();
}

void system_sleep() noexcept { dog.pause(); }
void system_wake() noexcept { dog.resume(); }

}  // namespace pectin::watchdog
