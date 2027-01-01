// SPDX-License-Identifier: MIT
// Displays on RP1's CAM/DISP connectors. Based on Viet Nhat Thai's driver for one display (pull request 78).
#include "dsi_rp1.hpp"
#include "boot_device.hpp"
#include "dsi_tree.hpp"
#include "io_sync.hpp"
#include "rp1.hpp"
#include "rp1_endpoint.hpp"
#include "rp1_msi.hpp"
#include "rp1_qos.hpp"

namespace pectin::dsi {
namespace {

struct State {
    MmioRegion dma, host, cfg, clocks;
    IOSimpleLock *irq_lock;
    void (*vblank)(uint64_t);
    Link link;
    uint64_t address;
    uint32_t frames;
    bool running, underflow, reported;
};
State s{};

const Panel &panel() { return bootdev::display_port().panel; }
// The camera of the same connector uses the same interrupt. The firmware's tree decides which of them is there.
unsigned line() { return 47u + panel().port; }
unsigned vector() { return 7u + panel().port; }

uint64_t deadline(uint64_t us) {
    uint64_t ticks = 0;
    kpi_nanoseconds_to_absolutetime(us * 1000, &ticks);
    return kpi_mach_absolute_time() + ticks;
}

struct InterruptLock {
    const bool enabled = kpi_ml_set_interrupts_enabled(false);
    InterruptLock() { kpi_IOSimpleLockLock(s.irq_lock); }
    ~InterruptLock() {
        kpi_IOSimpleLockUnlock(s.irq_lock);
        kpi_ml_set_interrupts_enabled(enabled);
    }
};

void on_frame(OSObject *, void *, IOService *, int) {
    kpi_IOSimpleLockLock(s.irq_lock);
    const auto flags = s.dma.rd32(8);
    if (s.running && flags != UINT32_MAX && (flags & dma_underflow)) {
        __atomic_store_n(&s.underflow, true, __ATOMIC_RELEASE);
        s.dma.wr32(4, dma_ready);   // one report is enough
    }
    s.dma.wr32(8, flags);
    rp1::msi::acknowledge(line());
    if (!s.running) {
        if (flags & dma_empty) kpi_thread_wakeup_prim(&s.running, false, kThreadAwakened);
    } else if (flags != UINT32_MAX && (flags & dma_ready)) {
        __atomic_add_fetch(&s.frames, 1u, __ATOMIC_RELEASE);
        s.vblank(kpi_mach_absolute_time());
        kpi_thread_wakeup_prim(&s.frames, false, kThreadAwakened);
    }
    kpi_IOSimpleLockUnlock(s.irq_lock);
}

void wait_empty(uint64_t us) {
    const auto end = deadline(us);
    bool sleep;
    {
        InterruptLock held;
        sleep = !dma_idle(s.dma) && kpi_assert_wait_deadline(&s.running, 0, end) == kThreadWaiting;
        if (sleep) s.dma.wr32(4, dma_empty);
    }
    if (sleep) (void)kpi_thread_block(nullptr);
}

void set_clock(unsigned offset, unsigned parent, uint32_t divider, bool fraction) {
    constexpr uint32_t enable = 1u << 11;
    const auto ctrl = s.clocks.rd32(offset) & ~(enable | (31u << 5));
    s.clocks.wr32(offset, ctrl);
    udelay(5);
    s.clocks.wr32(offset + 4, divider >> 16);
    if (fraction) s.clocks.wr32(offset + 8, divider << 16);
    s.clocks.wr32(offset, ctrl | (parent << 5) | enable);
    udelay(10);
}
unsigned cfg_clock() { return 0xc4 + 0x10 * panel().port; }
unsigned pixel_clock() { return 0x4020 + 0x10 * panel().port; }

bool configure_priorities(uint32_t priorities) {
    auto *lock = rp1::configuration_lock();
    if (!lock) return false;
    platform::ScopedIoLock held(lock);
    MmioRegion host;
    return host.map(platform::kPcie2RcBase, 0x10000) && rp1::enable_priorities(host, priorities);
}

bool connect() {
    const uint64_t rp = rp1::base(), base = rp + (panel().port ? 0x130000 : 0x118000);
    if (!rp || !rp1::msi::prepare(rp) || !s.clocks.map(rp + 0x18000, 0x5000) || !s.host.map(base + 0x4000, 0x1000) ||
        !s.cfg.map(base + 0x8000, 0x1000) || !s.dma.map(base, 0x1000)) return false;
    s.irq_lock = kpi_IOSimpleLockAlloc();
    auto *entry = kpi_IOBSDRegistryEntryForDeviceTree("/arm-io/rp1-msi");
    auto *nub = entry ? static_cast<IOService *>(kpi_OSMetaClassBase_metaCast(entry, "IOService")) : nullptr;
    if (!s.irq_lock || !nub) return false;
    if (kpi_IOService_registerInterrupt(nub, vector(), reinterpret_cast<OSObject *>(nub), on_frame, nullptr)) return false;
    if (!kpi_IOService_enableInterrupt(nub, vector()) &&
        rp1::msi::route(line(), vector(), rp1::msi::Trigger::level)) return true;
    kpi_IOService_disableInterrupt(nub, vector());
    kpi_IOService_unregisterInterrupt(nub, vector());
    return false;
}

void stop() {
    {
        InterruptLock held;
        s.running = false;
        s.dma.wr32(4, 0);
    }
    if (stop_dma(s.dma, wait_empty)) {
        s.cfg.wr32(0x2c, 0);
        stop_host(s.host);
        s.clocks.wr32(pixel_clock(), s.clocks.rd32(pixel_clock()) & ~(1u << 11));
    } else {
        klog("[pectin:dsi] DMA does not stop, its clock stays on\n");
    }
    // No frame follows. This retires a flip that still waits for one.
    __atomic_add_fetch(&s.frames, 2u, __ATOMIC_RELEASE);
    kpi_thread_wakeup_prim(&s.frames, false, kThreadAwakened);
}

// Sets up everything, because RP1 loses its power in a deep sleep.
bool run() {
    const auto &port = bootdev::display_port();
    const char *stage = "idle DMA";
    set_clock(cfg_clock(), 0, 2u << 16, false);   // 25 MHz
    if (dma_idle(s.dma)) {
        s.cfg.wr32(0x2c, 0);
        s.cfg.wr32(4, 0);   // DSI, not CSI
        s.dma.wr32(4, 0);
        if (port.vdm_qos && !configure_priorities(port.vdm_qos))
            klog("[pectin:dsi] cannot confirm RP1's PCIe priorities\n");
        stage = "PHY lock";
        if (start_host(s.host, port.panel, s.link, udelay)) {
            set_clock(pixel_clock(), s.link.from_link ? 3 : 0, s.link.pixel_divider, true);
            stage = "stop state";
            if (lanes_ready(s.host, port.panel, udelay)) {
                stage = "first frame";
                s.host.wr32(0x34, 0);   // video mode
                configure_dma(s.dma, port.panel);
                s.cfg.wr32(0x2c, 2);
                const auto before = frame();
                {
                    InterruptLock held;
                    s.running = true;
                    queue(s.dma, platform::phys_to_rp1_dma(s.address), port.panel.pitch());
                }
                wait_frame(before, 100000);
                if (frame() != before) return true;
            }
        }
    }
    klog("[pectin:dsi] DISP%u: no %s, PHY=%#x DMA=%#x\n", port.panel.port, stage, s.host.rd32(0xb0), s.dma.rd32(0x3c));
    stop();
    return false;
}

} // namespace

uint32_t frame() noexcept { return __atomic_load_n(&s.frames, __ATOMIC_ACQUIRE); }
uint32_t refresh_mhz() noexcept { return s.link.refresh_mhz; }
bool idle() noexcept { return !s.dma.valid() || dma_idle(s.dma); }

void wait_frame(uint32_t previous, uint64_t timeout_us) noexcept {
    const auto end = deadline(timeout_us);
    bool sleep;
    {
        InterruptLock held;
        sleep = previous == frame() && kpi_assert_wait_deadline(&s.frames, 0, end) == kThreadWaiting;
    }
    if (sleep) (void)kpi_thread_block(nullptr);
    // Not from the interrupt
    if (__atomic_load_n(&s.underflow, __ATOMIC_ACQUIRE) && !__atomic_exchange_n(&s.reported, true, __ATOMIC_RELAXED))
        klog("[pectin:dsi] memory was too slow for the display at frame %u, panics=%#x\n", frame(), s.dma.rd32(0x38));
}

uint32_t flip(uint64_t physical) noexcept {
    InterruptLock held;
    s.address = physical;
    if (!s.running) return frame();
    platform::dsb_sy();
    queue(s.dma, platform::phys_to_rp1_dma(physical), panel().pitch());
    // A flag that is already set belongs to the frame before.
    return frame() + 1u + (s.dma.rd32(8) & dma_ready);
}

bool blank(bool off) noexcept {
    if (off != s.running) return true;
    if (!off) return run();
    stop();
    return true;
}

bool start(uint64_t physical, void (*vblank)(uint64_t)) noexcept {
    const auto &port = bootdev::display_port();
    if (!plan(port.panel, port.pll_sys, s.link)) {
        klog("[pectin:dsi] DISP%u: %ux%u with a clock of %u Hz does not fit %u lanes\n", port.panel.port,
             port.panel.x.active, port.panel.y.active, port.panel.pixel_hz, port.panel.lanes);
        return false;
    }
    s.vblank = vblank;
    s.address = physical;
    if (!connect()) {
        klog("[pectin:dsi] DISP%u: RP1 or its interrupt is not available\n", port.panel.port);
        return false;
    }
    return run();
}

} // namespace pectin::dsi
