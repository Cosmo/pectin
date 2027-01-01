#pragma once

namespace pectin::vmm_identity {

// Processes that must drive real hardware although the kernelcache was built
// for a virtual machine. All others keep the value from /defaults.
//
// WindowServer: 26B131 QuartzCore composites virtual displays in RGBA16Float
// and real ones in BGRA8, which is what the HVS scans out.
// corebrightnessd: sets how bright the display gets itself, in a virtual machine
// it leaves that to the host.
// bluetoothd: opens the UART transport only on real hardware.
constexpr bool is(const char *process, const char *name) noexcept {
    unsigned i = 0;
    while (name[i] && process[i] == name[i]) ++i;
    return process[i] == name[i];
}

constexpr bool native(const char *process, bool bluetooth) noexcept {
    return is(process, "WindowServer") || is(process, "corebrightnessd") ||
           (bluetooth && is(process, "bluetoothd"));
}

// IOKit decides by hw.model whether macOS offers Low Power, separately in each process that shows,
// stores or applies the setting: the Energy settings, Control Center, powerd and pmset. They see
// the Mac mini with M4. All other processes see VirtualMac2,1.
inline constexpr char kLowPowerModel[] = "Mac16,10";

constexpr bool offers_low_power(const char *process) noexcept {
    return is(process, "PowerPreferences") || is(process, "ControlCenter") || is(process, "powerd") ||
           is(process, "pmset");
}

// Called once the onboard Bluetooth controller is registered.
void enable_bluetooth() noexcept;

}  // namespace pectin::vmm_identity
