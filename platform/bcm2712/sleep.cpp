#include "sleep.hpp"

#include "bluetooth_cyw43455.hpp"
#include "boot_device.hpp"
#include "cam_rp1_csi.hpp"
#include "display_bcm2712.hpp"
#include "eth_rp1_macb.hpp"
#include "hevc_service.hpp"
#include "nvme_bcm2712.hpp"
#include "pcie_link.hpp"
#include "platform.hpp"
#include "power_plane.hpp"
#include "pwrbtn_bcm2712.hpp"
#include "rp1_msi.hpp"
#include "rtc_bcm2712.hpp"
#include "sdhci_bcm2712.hpp"
#include "service_class.hpp"
#include "sysinfo_pi5.hpp"
#include "uart_log.hpp"
#include "v3d71_hw.hpp"
#include "vc_mailbox.hpp"
#include "watchdog.hpp"
#include "wifi_cyw43455.hpp"

namespace pectin::apple_usb {
void system_wake() noexcept;
}

namespace pectin::sleep {
namespace {

inline constexpr uint32_t kInstanceBytes = 0x180;
ServiceClass<kInstanceBytes> service{};

// Pins and GPIO lines. The pin controllers of the D0 stepping are shorter,
// and a read past their end is a bus error. The device tree gives the first one
// 8 words, but the last of them doesn't answer.
constexpr Block blocks[2][4] = {
    {{0x107d504100, 12, false}, {0x107d510700, 8, false}, {0x107d508500, 16, true}, {0x107d517c00, 16, true}},
    {{0x107d504100, 7, false}, {0x107d510700, 7, false}, {0x107d508500, 16, true}, {0x107d517c00, 16, true}},
};
// Level 2 interrupt controllers of the HVS, HDMI and the GPIO lines.
constexpr Mask masks[] = {
    {0x107c502000, 0x0c, 0x10, 0x14}, {0x107d510600, 0x0c, 0x10, 0x14}, {0x107d508400, 0x04, 0x08, 0x0c}};
constexpr uint64_t mips[] = {rp1::msi::mipBase, rp1::msi::mip1Base};
constexpr uint64_t calibration = 0x10'0011'9500; // reset-controller@119500

struct State {
    const Block *blocks;
    MmioRegion block[4], mask[3], mip[2], pcie, resets, rescal;
    uint32_t block_words[4][16], mask_word[3], mip_words[2][3][2];
    platform::pcie::Settings link;
    rp1::msi::Routes *routes;
    bool rp1_back;
};
State *state;   // set if the board can sleep deeply
bool deep;
uint64_t deep_from; // value of the counter from which on a sleep is deep, or 0
bool time_was_up;   // that, or a scheduled wake, ended the last sleep. In a deep one, the clock's alarm

// Calls of kernel/shim/el2.c
constexpr uint64_t kSleepKind = 0x7777000d, kTakeWake = 0x7777000a;
constexpr uint64_t kTimeWasUp = 1;
int64_t el2_call(uint64_t id, uint64_t first, uint64_t second = 0) noexcept {
    register uint64_t x0 __asm__("x0") = id;
    register uint64_t x1 __asm__("x1") = first;
    register uint64_t x2 __asm__("x2") = second;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2) : "memory");
    return static_cast<int64_t>(x0);
}

// As the kernel keeps them (kIOPMDeepSleepEnabledKey and kIOPMDeepSleepDelayKey in IOPM.h), always with these types
Standby standby() noexcept {
    const auto *root = reinterpret_cast<const IORegistryEntry *>(kpi_IOService_getPMRootDomain());
    if (!root || !state) return {};
    auto *delay = kpi_IORegistryEntry_copyProperty(root, "Standby Delay");
    if (!delay) return read_standby(false, false, 0);
    const uint64_t seconds = kpi_OSNumber_unsigned64BitValue(delay);
    kpi_OSObject_release(delay);
    auto *enabled = kpi_IORegistryEntry_copyProperty(root, "Standby Enabled");
    if (enabled) kpi_OSObject_release(enabled); // the two boolean objects always exist
    return read_standby(enabled == kpi_OSBoolean_withBoolean(true), true, seconds);
}

void set_deep(bool on) noexcept { __atomic_store_n(&deep, on, __ATOMIC_RELEASE); }

// These messages leave out a wake with the screen off, and the sleep that follows it.
IOReturn system_power(void *, void *, uint32_t type, IOService *, void *, unsigned long) noexcept {
    if (type == power::will_sleep) {
        const auto wanted = standby();
        if (wanted.on && !wanted.seconds) set_deep(true);
    } else if (type == power::will_not_sleep || type == power::will_wake) {
        set_deep(false);
        deep_from = 0;
    }
    return kIOReturnSuccess;
}

void pause(uint32_t us) noexcept { kpi_IODelay(us); }

// Threads still run. Apple's drivers have already stopped, USB included. Each
// call keeps its driver's locks until start_drivers(), on this same thread.
void stop_drivers() noexcept {
    bt::system_sleep();
    cam::system_sleep();
    hevc::service::system_sleep();
    display::system_sleep();
    v3d::system_sleep();
    eth::system_sleep();
    nvme::system_sleep();
    sdhci::system_sleep();
    mbox::system_sleep(); // last, because the others call the firmware
}

// One CPU is left and its interrupts are off.
void quiesce() noexcept {
    auto &s = *state;
    watchdog::system_sleep();
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned word = 0; word < s.blocks[i].words; ++word)
            if (is_kept(s.blocks[i], word)) s.block_words[i][word] = s.block[i].rd32(4 * word);
    for (unsigned i = 0; i < 3; ++i) s.mask_word[i] = s.mask[i].rd32(masks[i].status);
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned reg = 0; reg < 3; ++reg)
            for (unsigned bank = 0; bank < 2; ++bank)
                s.mip_words[i][reg][bank] = s.mip[i].rd32(rp1::msi::mip0::kept[reg] + rp1::msi::mip0::bankStride * bank);
    rp1::msi::save(*s.routes);
    if (s.link.save(s.pcie)) platform::pcie::turn_off(s.pcie, pause);
}

// The same CPU on the way back, also when the firmware refused to sleep.
void activate() noexcept {
    auto &s = *state;
    calibrate(s.rescal, pause);
    s.rp1_back = s.link.restore(s.pcie, s.resets, platform::pcie::pcie2_reset, pause);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned word = 0; word < s.blocks[i].words; ++word)
            if (is_kept(s.blocks[i], word)) s.block[i].wr32(4 * word, s.block_words[i][word]);
    for (unsigned i = 0; i < 3; ++i) write_mask(s.mask[i], masks[i], s.mask_word[i]);
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned reg = 0; reg < 3; ++reg)
            for (unsigned bank = 0; bank < 2; ++bank)
                s.mip[i].wr32(rp1::msi::mip0::kept[reg] + rp1::msi::mip0::bankStride * bank, s.mip_words[i][reg][bank]);
    if (s.rp1_back) rp1::msi::restore(*s.routes);
    watchdog::system_wake();
}

void start_drivers() noexcept {
    const bool rp1 = state->rp1_back;
    klog("[pectin:sleep] awake, RP1 %s\n", rp1 ? "is back" : "did not come back");
    mbox::system_wake();
    time_was_up = rtc::end_wake_alarm();
    nvme::system_wake(rp1);
    sdhci::system_wake();
    if (rp1) apple_usb::system_wake();
    v3d::system_wake();
    display::system_wake(rp1);
    if (rp1) eth::system_wake();
    cam::system_wake(rp1);
    hevc::service::system_wake();
    bt::system_wake();
    if (!time_was_up) pwrbtn::system_wake();
}

// Threads still run, and macOS has turned off its devices.
void begin() noexcept {
    const auto wanted = standby();
    if (!wanted.on) deep_from = 0;
    else if (!deep_from) deep_from = counter() + wanted.seconds * counter_frequency();
    (void)el2_call(kSleepKind, is_deep(), sooner(deep_from, rtc::wake_ticks()));
    if (!is_deep()) return;
    rtc::set_wake_alarm();
    stop_drivers();
}
void end() noexcept {
    if (is_deep()) start_drivers();
    else time_was_up = el2_call(kTakeWake, kTimeWasUp) == 1;
    if (!time_was_up) deep_from = 0;
    rtc::slept(time_was_up, is_deep());
}

// The kernel calls each action by the name of its property.
constexpr struct {
    const char *name;
    void (*run)() noexcept;
} actions[] = {{"IOPlatformSleepAction", begin},
               {"IOPlatformQuiesceAction", +[]() noexcept { if (is_deep()) quiesce(); }},
               {"IOPlatformActiveAction", +[]() noexcept { if (is_deep()) activate(); }},
               {"IOPlatformWakeAction", end}};
constexpr uint32_t priority = 1000;

bool equal(const char *a, const char *b) noexcept {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

IOReturn call(void *, const void *function, bool, void *, void *, void *, void *) noexcept {
    const char *text = kpi_OSString_getCStringNoCopy(function);
    for (const auto &action : actions) {
        if (!text || !equal(text, action.name)) continue;
        action.run();
        return kIOReturnSuccess;
    }
    return kIOReturnUnsupported;
}

bool map() noexcept {
    auto &s = *state;
    uint32_t revision = 0;
    if (!mbox::get_board_rev(&revision)) return false;
    s.blocks = blocks[platform::is_bcm2712_d0(revision)];
    for (unsigned i = 0; i < 4; ++i)
        if (!s.block[i].map(s.blocks[i].base, 4 * s.blocks[i].words)) return false;
    for (unsigned i = 0; i < 3; ++i)
        if (!s.mask[i].map(masks[i].base, 0x18)) return false;
    for (unsigned i = 0; i < 2; ++i)
        if (!s.mip[i].map(mips[i], rp1::msi::mipSize)) return false;
    s.routes = rp1::msi::allocate_routes();
    return s.routes && s.pcie.map(platform::kPcie2RcBase, 0x10000) &&
           s.resets.map(platform::pcie::bridge_resets, 0x30) && s.rescal.map(calibration, 0x10);
}

// What the board or a driver can't bring back after a deep sleep
const char *obstacle() noexcept {
    if (el2_call(kSleepKind, true) != 0) return "the bootloader or TF-A does not offer it";
    (void)el2_call(kSleepKind, false);
    if (bootdev::booted_from_usb()) return "macOS runs from USB";
    if (bootdev::usb_c_host()) return "the USB-C port takes USB devices";
    if (nvme::behind_switch()) return "the SSD is behind a PCIe switch";
    if (sysinfo::memory_layout == sysinfo::MemoryLayout::changed)
        return "it needs the default SDRAM_BANKLOW, see docs/memory.md";
    if (sysinfo::memory_layout == sysinfo::MemoryLayout::unknown) klog("[pectin:sleep] SDRAM_BANKLOW is unknown, deep sleep needs its default\n");
    return nullptr;
}

bool prepare_deep() noexcept {
    const char *why = obstacle();
    if (!why && (state = static_cast<State *>(kpi_IOMallocData(sizeof(State))))) {
        mem_zero(state, sizeof(State));
        if (map() && kpi_registerPrioritySleepWakeInterest(system_power, nullptr, nullptr)) return true;
        state = nullptr;   // its mappings stay
    }
    klog("[pectin:sleep] no deep sleep: %s\n", why ? why : "not enough resources");
    return false;
}

bool define() noexcept {
    void *module = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!module) return false;
    const bool named = service.type.init("PectinSleep", &kpi_gMetaClass_IOService, kInstanceBytes,
                                         [](const OSMetaClass *) -> OSObject * { return nullptr; });
    if (kpi_OSMetaClass_postModLoad(module) != 0 || !named) return false;
    return service.prepare(kpi_vtable_IOService, kpi::kVtableSlotsIOService, [](uint64_t *methods) {
        const auto keep = +[](void *) noexcept {};
        set_vslot(methods, kpi::kSlotDtorD1, keep);
        set_vslot(methods, kpi::kSlotDtorD0, keep);
        set_vslot(methods, kpi::kSlotGetMetaClass,
                  +[](const void *) noexcept -> const OSMetaClass * { return service.type.as_meta(); });
        set_vslot(methods, kpi::kSlotCallPlatformFunction, call);
        // Unlike the messages for sleep and wake, this also reports a wake with the screen off.
        set_vslot(methods, kpi::kSlotSetPowerState, +[](void *, uint64_t state, IOService *) noexcept -> IOReturn {
            const bool asleep = state == 0;
            if (asleep) wifi::set_asleep(true, is_deep());
            mbox::set_asleep(asleep);   // last, because the work before it is faster at full speed
            if (!asleep) {
                wifi::set_asleep(false);
                // The time for a light sleep was up. macOS sleeps again by itself, unless someone uses the Pi now.
                set_deep(time_was_up && deep_from && counter() >= deep_from);
            }
            return kIOReturnSuccess;   // kIOPMAckImplied
        });
    });
}

bool publish() noexcept {
    auto *resources = kpi_IOService_getResourceService();
    if (!resources || !define()) return false;
    auto *node = service.create(kpi_IOService_ctor);
    if (!node || !kpi_IOService_init(node, nullptr)) return false;
    kpi_IORegistryEntry_setName(node, "PectinSleep", nullptr);
    for (const auto &action : actions) kpi_IORegistryEntry_setPropU64(node, action.name, priority, 32);
    // Without this feature, macOS accepts standbydelay but keeps it from the kernel.
    if (prepare_deep()) kpi_IOPMrootDomain_publishFeature(kpi_IOService_getPMRootDomain(), "DeepSleep");
    if (!kpi_IOService_attach(node, resources) || !kpi_IOService_start(node, resources) || !power::join(node))
        return false;
    kpi_IOService_registerService(node, 0);   // the kernel looks for the actions of registered services
    return true;
}

} // namespace

bool can_turn_deep() noexcept { return standby().on; }

bool is_deep() noexcept { return __atomic_load_n(&deep, __ATOMIC_ACQUIRE); }

[[gnu::cold, clang::minsize]] void start() noexcept {
    if (!publish()) klog("[pectin:sleep] not in the power plane: sleep saves less power\n");
}

} // namespace pectin::sleep
