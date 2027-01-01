// SPDX-License-Identifier: MIT
// A display on CAM/DISP gets RP1's priorities before its link starts, each time.
#include "../../drivers/display/dsi_rp1.cpp"
#include <cassert>
#include <cstdio>
#include <map>
#include <vector>

using namespace pectin;
static dsi::Config port;
static std::map<uint64_t, std::vector<uint32_t>> registers;
static unsigned prioritized;

const dsi::Config &bootdev::display_port() noexcept { return port; }
uint64_t rp1::base() noexcept { return 0x1f00000000; }
void rp1::prioritize() noexcept {
    assert(!registers[base() + 0x11c000][0xa0 / 4]); // The PHY is still off.
    ++prioritized;
}
bool rp1::msi::prepare(uint64_t) { return true; }
bool rp1::msi::route(unsigned, unsigned, Trigger, unsigned) { return true; }
void rp1::msi::acknowledge(unsigned) {}
extern "C" {
uintptr_t kpi_ml_io_map(uint64_t address, uint64_t bytes) {
    auto &block = registers[address];
    block.resize(bytes / 4);
    return reinterpret_cast<uintptr_t>(block.data());
}
uint64_t kpi_mach_absolute_time() { return 0; }
void kpi_nanoseconds_to_absolutetime(uint64_t ns, uint64_t *ticks) { *ticks = ns; }
bool kpi_ml_set_interrupts_enabled(bool) { return true; }
IOSimpleLock *kpi_IOSimpleLockAlloc() { return reinterpret_cast<IOSimpleLock *>(&registers); }
void kpi_IOSimpleLockLock(IOSimpleLock *) {}
void kpi_IOSimpleLockUnlock(IOSimpleLock *) {}
int kpi_assert_wait_deadline(void *, uint32_t, uint64_t) { return 0; }
int kpi_thread_block(void (*)(void *, int)) { return 0; }
int kpi_thread_wakeup_prim(void *, bool, int) { return 0; }
IORegistryEntry *kpi_IOBSDRegistryEntryForDeviceTree(const char *) { return reinterpret_cast<IORegistryEntry *>(&registers); }
void *kpi_OSMetaClassBase_metaCast(const void *object, const char *) { return const_cast<void *>(object); }
IOReturn kpi_IOService_registerInterrupt(IOService *, int, OSObject *, IOInterruptHandlerFn, void *) { return 0; }
IOReturn kpi_IOService_unregisterInterrupt(IOService *, int) { return 0; }
IOReturn kpi_IOService_enableInterrupt(IOService *, int) { return 0; }
IOReturn kpi_IOService_disableInterrupt(IOService *, int) { return 0; }
void pectin_darwin_iolog_tramp(const char *, const uint64_t *, size_t) {}
}

int main() {
    port.connected = true;
    port.pll_sys = 200000000;
    port.panel.lanes = 1;
    port.panel.pixel_hz = 30000000;
    port.panel.x = {840, 46, 2, 44};
    port.panel.y = {480, 16, 2, 18};
    // No PHY answers here, so the link doesn't come up.
    assert(!dsi::start(0x1000, nullptr) && prioritized == 1);
    assert(!dsi::blank(false) && prioritized == 2);
    puts("PASS a display on CAM/DISP gets RP1's priorities");
}
