// SPDX-License-Identifier: MIT
#include "dsi_rp1.hpp"
#include "boot_device.hpp"
#include "dsi_tree.hpp"
#include "io_sync.hpp"
#include "rp1.hpp"
#include "rp1_endpoint.hpp"
#include "rp1_qos.hpp"
#include "transaction.hpp"

namespace pectin::dsi {
namespace {

// MIPI0 shares vector 7 with CSI0. The firmware tree excludes the camera
// before either driver can set up its interrupt.
constexpr unsigned mipi = 47, wire = 13;
constexpr unsigned mipi_vector = 7, wire_vector = 11;
constexpr unsigned controller = 0x45, touchscreen = 0x38;
constexpr unsigned id = 0x80;

struct State {
    MmioRegion dma, host, cfg, clocks, gpio, pads, bus;
    IOLock *bus_lock;
    IOSimpleLock *irq_lock;
    void (*vblank)(uint64_t);
    uint32_t frames, faults, reported;
    bool waiting, submitted;
    bool stopping; // written under both locks, read under either
};
State s{};

uint64_t deadline(uint64_t us) {
    uint64_t ticks = 0;
    kpi_nanoseconds_to_absolutetime(us * 1000, &ticks);
    return kpi_mach_absolute_time() + ticks;
}

void on_frame(OSObject *, void *, IOService *, int) {
    kpi_IOSimpleLockLock(s.irq_lock);
    const auto flags = s.dma.rd32(8);
    if (!s.stopping && flags != UINT32_MAX && (flags & dma_faults)) {
        // Mask each fault after the first report. DMA ready stays enabled.
        const auto seen = __atomic_or_fetch(&s.faults, flags & dma_faults, __ATOMIC_RELEASE);
        s.dma.wr32(4, dma_ready | (dma_faults & ~seen));
    }
    s.dma.wr32(8, flags);
    rp1::msi::acknowledge(mipi);
    if (s.stopping) {
        if (flags & dma_empty) kpi_thread_wakeup_prim(&s.submitted, false, kThreadAwakened);
    } else if (flags != UINT32_MAX && (flags & dma_ready)) {
        __atomic_add_fetch(&s.frames, 1u, __ATOMIC_RELEASE);
        s.vblank(kpi_mach_absolute_time());
        kpi_thread_wakeup_prim(&s.frames, false, kThreadAwakened);
    }
    kpi_IOSimpleLockUnlock(s.irq_lock);
}

void wait_empty(uint64_t us) {
    const auto end = deadline(us);
    const bool irq = kpi_ml_set_interrupts_enabled(false);
    kpi_IOSimpleLockLock(s.irq_lock);
    const bool sleep = !dma_idle(s.dma) && kpi_assert_wait_deadline(&s.submitted, 0, end) == kThreadWaiting;
    if (sleep) s.dma.wr32(4, dma_empty);
    kpi_IOSimpleLockUnlock(s.irq_lock);
    kpi_ml_set_interrupts_enabled(irq);
    if (sleep) (void)kpi_thread_block(nullptr);
}

void on_wire(OSObject *, void *, IOService *, int) {
    s.bus.wr32(i2c::kDwIcIntrMask, 0);
    rp1::msi::acknowledge(wire);
    kpi_thread_wakeup_prim(&s.waiting, false, kThreadAwakened);
}

bool route(IOService *nub, unsigned line, unsigned vector, IOInterruptHandlerFn handler) {
    auto *owner = reinterpret_cast<OSObject *>(nub);
    if (kpi_IOService_registerInterrupt(nub, vector, owner, handler, nullptr)) return false;
    if (!kpi_IOService_enableInterrupt(nub, vector) &&
        rp1::msi::route(line, vector, rp1::msi::Trigger::level)) return true;
    kpi_IOService_disableInterrupt(nub, vector);
    kpi_IOService_unregisterInterrupt(nub, vector);
    return false;
}

// Only one transaction at a time. Register the wait before unmasking
// the level source so a byte already in the FIFO cannot lose its wakeup.
void wait_wire(uint32_t mask, uint64_t us) {
    if (kpi_assert_wait_deadline(&s.waiting, 0, deadline(us)) == kThreadWaiting) {
        s.bus.wr32(i2c::kDwIcIntrMask, mask);
        (void)kpi_thread_block(nullptr);
        s.bus.wr32(i2c::kDwIcIntrMask, 0);
    }
}

bool transfer(unsigned address, const uint8_t *tx, unsigned n, uint8_t *rx = nullptr, unsigned m = 0) {
    return i2c::transfer(s.bus, now_usec, bootdev::display_port().bus_clock, 100000,
                         address, tx, n, rx, m, wait_wire) == i2c::Result::success;
}

bool put(uint8_t reg, uint8_t value) {
    const uint8_t command[] = {reg, value};
    const bool ok = transfer(controller, command, 2);
    kpi_IOSleep(6);
    return ok;
}

bool identify() {
    // The controller requires a STOP between the index and the byte.
    const uint8_t index = id;
    uint8_t version = 0;
    if (transfer(controller, &index, 1)) {
        udelay(200);
        if (transfer(controller, nullptr, 0, &version, 1)) {
            if (known_controller(version)) return true;
            klog("[pectin:dsi] unknown panel controller revision %#x\n", version);
            return false;
        }
    }
    klog("[pectin:dsi] cannot read panel controller ID on I2C6 at 0x45\n");
    return false;
}

bool power_on() {
    if (!put(power, 0)) return false;
    kpi_IOSleep(100);
    // Panel regulator ports A/B/C: scan direction, main rail, LED enable.
    if (!put(pwm, 0) || !put(port_c, 0) || !put(port_a, 4) ||
        !put(port_b, 0x80) || !put(port_c, 1)) return false;
    kpi_IOSleep(80);
    // Release LCD and bridge reset, then write zero to bridge register 0x47c.
    if (!put(port_c, 0x0d) || !put(0x8d, 4) || !put(0x8c, 0x7c) ||
        !put(0x90, 0) || !put(0x91, 0)) return false;
    kpi_IOSleep(100);
    return !bootdev::display_port().touch || put(port_c, 0x0f);
}

constexpr unsigned cfg_clock = 0xc4, dpi_clock = 0x4020, enable = 1u << 11;
void set_clock(unsigned offset, unsigned parent, unsigned divider) {
    const auto ctrl = s.clocks.rd32(offset) & ~(enable | (31u << 5));
    s.clocks.wr32(offset, ctrl);
    udelay(5);
    s.clocks.wr32(offset + 4, divider);
    if (offset == dpi_clock) s.clocks.wr32(offset + 8, 0);
    s.clocks.wr32(offset, ctrl | (parent << 5) | enable);
    udelay(10);
}

bool configure_priorities(uint32_t priorities) {
    auto *lock = rp1::configuration_lock();
    if (!lock) return false;
    platform::ScopedIoLock held(lock);
    MmioRegion host;
    return host.map(platform::kPcie2RcBase, 0x10000) && rp1::enable_priorities(host, priorities);
}

bool connect(uint64_t base) {
    if (!base || !rp1::msi::prepare(base) ||
        !s.bus.map(base + 0x88000, 0x1000) || !s.gpio.map(base + 0xd8000, 0x1000) ||
        !s.pads.map(base + 0xf8000, 0x1000) || !s.clocks.map(base + 0x18000, 0x5000) ||
        !s.dma.map(base + 0x118000, 0x1000) || !s.host.map(base + 0x11c000, 0x1000) ||
        !s.cfg.map(base + 0x120000, 0x1000)) return false;
    s.irq_lock = kpi_IOSimpleLockAlloc();
    s.bus_lock = kpi_IOLockAlloc();
    if (!s.irq_lock || !s.bus_lock || (s.bus.rd32(i2c::kDwIcStatus) & i2c::kDwStatusActivity)) return false;
    auto *entry = kpi_IOBSDRegistryEntryForDeviceTree("/arm-io/rp1-msi");
    if (!entry) return false;
    auto *nub = static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry, "IOService"));
    s.bus.wr32(i2c::kDwIcIntrMask, 0);
    if (!nub || !route(nub, wire, wire_vector, on_wire)) return false;

    // Bank 2 starts at GPIO34. GPIO38/39 are SDA6/SCL6 on CAM/DISP0.
    for (unsigned i = 4; i <= 5; ++i) {
        const unsigned pad = 4 + 4 * i, ctrl = 4 + 8 * i;
        s.pads.wr32(pad, (s.pads.rd32(pad) & ~0xfcu) | 0x7au); // input, 12 mA, pull-up, Schmitt
        s.gpio.wr32(ctrl, (s.gpio.rd32(ctrl) & ~31u) | 3u);
    }
    platform::dsb_sy();
    if (!identify()) return false;
    set_clock(cfg_clock, 0, 2);
    if (!dma_idle(s.dma)) {
        klog("[pectin:dsi] DMA busy or inaccessible before startup\n");
        return false;
    }
    s.cfg.wr32(0x2c, 0);
    s.cfg.wr32(4, 0); // select DSI
    s.dma.wr32(4, 0);
    return route(nub, mipi, mipi_vector, on_frame);
}

} // namespace

uint32_t frame() noexcept { return __atomic_load_n(&s.frames, __ATOMIC_ACQUIRE); }

bool wait_frame(uint32_t previous, uint64_t timeout_us) noexcept {
    const auto end = deadline(timeout_us);
    const bool irq = kpi_ml_set_interrupts_enabled(false);
    kpi_IOSimpleLockLock(s.irq_lock);
    const bool running = !s.stopping;
    const bool sleep = running && previous == frame() && kpi_assert_wait_deadline(&s.frames, 0, end) == kThreadWaiting;
    kpi_IOSimpleLockUnlock(s.irq_lock);
    kpi_ml_set_interrupts_enabled(irq);
    if (sleep) (void)kpi_thread_block(nullptr);
    // Log from thread context, never in the shared MIPI interrupt.
    const auto flags = __atomic_load_n(&s.faults, __ATOMIC_ACQUIRE);
    if (flags && (flags & ~__atomic_fetch_or(&s.reported, flags, __ATOMIC_RELAXED)))
        klog("[pectin:dsi] DMA fault flags=%#x frame=%u panics=%#x\n", flags, frame(), s.dma.rd32(0x38));
    return running;
}

bool flip(uint64_t physical, uint32_t &target) noexcept {
    const bool irq = kpi_ml_set_interrupts_enabled(false);
    kpi_IOSimpleLockLock(s.irq_lock);
    const bool running = !s.stopping;
    if (running) {
        platform::dsb_sy();
        queue(s.dma, platform::phys_to_rp1_dma(physical));
        // A ready flag that predates the write cannot retire this buffer.
        target = frame() + 1u + (s.dma.rd32(8) & dma_ready);
    }
    kpi_IOSimpleLockUnlock(s.irq_lock);
    kpi_ml_set_interrupts_enabled(irq);
    return running;
}

bool blank(bool off) noexcept {
    platform::ScopedIoLock lock(s.bus_lock);
    return !s.stopping && put(pwm, off ? 0 : 255);
}

bool idle() noexcept {
    return !s.submitted;
}

bool read_touch(uint8_t *report, unsigned size) noexcept {
    platform::ScopedIoLock lock(s.bus_lock);
    const uint8_t status = 2;
    return !s.stopping && transfer(touchscreen, &status, 1, report, size);
}

void shutdown() noexcept {
    platform::ScopedIoLock lock(s.bus_lock);
    if (s.stopping) return;
    // Exclude late flips and client-close unblanks. Keep the I2C interrupt
    // live and interrupts enabled throughout the panel's power sequence.
    const bool irq = kpi_ml_set_interrupts_enabled(false);
    kpi_IOSimpleLockLock(s.irq_lock);
    s.stopping = true;
    s.dma.wr32(4, 0);
    kpi_thread_wakeup_prim(&s.frames, false, kThreadAwakened);
    kpi_IOSimpleLockUnlock(s.irq_lock);
    kpi_ml_set_interrupts_enabled(irq);

    if (!power_down(put, kpi_IOSleep)) klog("[pectin:dsi] panel power-down not acknowledged\n");
    if (s.submitted && !stop_dma(s.dma, wait_empty)) {
        klog("[pectin:dsi] DMA still busy at shutdown, retaining clock and buffer\n");
        return;
    }
    s.submitted = false;
    s.cfg.wr32(0x2c, 0);
    stop_host(s.host);
    s.clocks.wr32(dpi_clock, s.clocks.rd32(dpi_clock) & ~enable);
}

bool start(uint64_t physical, void (*vblank)(uint64_t)) noexcept {
    if (!bootdev::display_port().panel || !physical || !vblank) return false;
    s.vblank = vblank;
    if (!connect(rp1::base())) {
        klog("[pectin:dsi] CAM/DISP0 link or panel controller unavailable\n");
        return false;
    }
    const char *stage = "panel power";
    bool ok = power_on();
    if (ok) {
        stage = "PHY lock";
        ok = start_host(s.host, udelay);
    }
    if (ok) {
        stage = "bridge setup";
        set_clock(dpi_clock, 3, 3); // DSI byte clock divided by three
        ok = configure_bridge(s.host, udelay, kpi_IOSleep);
    }
    if (ok) {
        const auto priorities = bootdev::display_port().vdm_qos;
        if (priorities && !configure_priorities(priorities))
            klog("[pectin:dsi] cannot confirm RP1 PCIe priority map\n");
        stage = "first DMA interrupt";
        s.host.wr32(0x34, 0);
        configure_dma(s.dma);
        s.cfg.wr32(0x2c, 2);
        const auto before = frame();
        s.submitted = true;
        queue(s.dma, platform::phys_to_rp1_dma(physical));
        wait_frame(before, 100000);
        if (frame() != before) {
            stage = "backlight";
            if (blank(false)) return true;
        }
    }
    klog("[pectin:dsi] %s failed, PHY=%#x FIFO=%#x DMA=%#x\n",
         stage, s.host.rd32(0xb0), s.host.rd32(0x74), s.dma.rd32(0x3c));
    shutdown();
    return false;
}

} // namespace pectin::dsi
