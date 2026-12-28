// SPDX-License-Identifier: MIT
#include "dsi_touch.hpp"
#include "dsi_rp1.hpp"
#include "dsi_tree.hpp"
#include "boot_device.hpp"
#include "pwrbtn_kpi_slots.hpp"
#include "vma2_kpi.hpp"

namespace pectin::dsi {
namespace {

struct IOWorkLoop;
struct IOHIDEvent;
extern "C" {
uint32_t kpi_OSMetaClass_getClassSize(const OSMetaClass *);
extern const uint64_t kpi_pwrbtn_vtable_IOHIDEventService[];
extern const OSMetaClass kpi_pwrbtn_gMetaClass_IOHIDEventService;
void kpi_pwrbtn_IOHIDEventService_ctor(void *, const OSMetaClass *);
bool kpi_pwrbtn_IOHIDEventService_init(void *, OSDictionary *);
bool kpi_pwrbtn_IOHIDEventService_start(void *, IOService *);
void kpi_pwrbtn_IOHIDEventService_dispatchEvent(void *, IOHIDEvent *, uint32_t);
IOWorkLoop *kpi_pwrbtn_IOWorkLoop_workLoop();
IOHIDEvent *kpi_IOHIDEvent_absolutePointerEvent(uint64_t timestamp, int32_t x, int32_t y, int32_t z,
                                                uint32_t buttons, uint32_t previous, uint32_t options);
}

constexpr auto name = "PectinDSITouch";
CustomMetaClass meta{};
IOWorkLoop *loop;
IOService *service;

OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }
void no_destroy(void *) noexcept {}
const OSMetaClass *get_meta(const void *) noexcept { return meta.as_meta(); }
IOWorkLoop *work_loop(const void *) noexcept { return loop; }
uint32_t usage_page(void *) noexcept { return 1; } // Generic Desktop
uint32_t usage(void *) noexcept { return 2; } // Mouse

bool publish(IOService *provider) {
    if (kpi_OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily")) return false;
    const auto *base = &kpi_pwrbtn_gMetaClass_IOHIDEventService;
    const auto size = kpi_OSMetaClass_getClassSize(base);
    if (!size || size > 0x400) return false;
    auto *module = kpi_OSMetaClass_preModLoad("com.apple.iokit.IOHIDFamily");
    if (!module) return false;
    const bool ok = meta.init(name, base, size, no_factory);
    if (kpi_OSMetaClass_postModLoad(module) || !ok) return false;
    auto *table = clone_vtable(kpi_pwrbtn_vtable_IOHIDEventService, kpi::kVtableSlotsIOHIDEventService);
    loop = kpi_pwrbtn_IOWorkLoop_workLoop();
    if (!loop || !table) return false;
    set_vslot(table, kpi::kSlotDtorD1, no_destroy);
    set_vslot(table, kpi::kSlotDtorD0, no_destroy);
    set_vslot(table, kpi::kSlotGetMetaClass, get_meta);
    set_vslot(table, kpi::kSlotPwrGetWorkLoop, work_loop);
    set_vslot(table, kpi::kSlotPwrGetPrimaryUsagePage, usage_page);
    set_vslot(table, kpi::kSlotPwrGetPrimaryUsage, usage);
    auto *object = kpi_IOMallocData(size);
    if (!object) return false;
    mem_zero(object, size);
    kpi_pwrbtn_IOHIDEventService_ctor(object, meta.as_meta());
    install_vptr(object, table);
    kpi_OSMetaClass_instanceConstructed(meta.as_meta());
    if (!kpi_pwrbtn_IOHIDEventService_init(object, nullptr)) return false;
    service = static_cast<IOService *>(object);
    kpi_IORegistryEntry_setName(service, name, nullptr);
    kpi_IORegistryEntry_setPropStr(service, "IOClass", name);
    kpi_IORegistryEntry_setPropStr(service, "Product", "DSI Touchscreen");
    kpi_IORegistryEntry_setPropStr(service, "Transport", "I2C");
    return kpi_IOService_attach(service, provider) && kpi_pwrbtn_IOHIDEventService_start(service, provider);
}

bool dispatch(Pointer point, bool previous) {
    auto *event = kpi_IOHIDEvent_absolutePointerEvent(kpi_mach_absolute_time(), point.x, point.y, 0,
                                                     point.down, previous, 0);
    if (!event) return false;
    kpi_pwrbtn_IOHIDEventService_dispatchEvent(service, event, 0);
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(event));
    return true;
}

void input(void *) {
    const auto &port = bootdev::display_port();
    Touch touch{port.invert_x, port.invert_y, port.swap_xy};
    // The 15-pin display cable has no touch interrupt. Use DMA ready
    // as the sampling clock and sleep on I2C6 for each transfer.
    for (;;) {
        const auto previous = frame();
        if (!wait_frame(previous, 100000)) return;
        Report report{};
        const bool ok = previous != frame() && read_touch(report.data, sizeof(report.data));
        touch.sample(ok ? &report : nullptr, dispatch);
    }
}

} // namespace

void start_touch(IOService *provider) noexcept {
    if (!bootdev::display_port().touch) return;
    if constexpr (!kpi::kHasAbsolutePointerEvent) {
        klog("[pectin:dsi] IOHIDEvent::absolutePointerEvent unavailable\n");
        return;
    }
    Report report{};
    // TD_STATUS may be stale until the first all-up sample.
    if (!read_touch(report.data, sizeof(report.data))) {
        klog("[pectin:dsi] no touch response at I2C6 address 0x38\n");
        return;
    }
    if (!publish(provider) || !kpi_IOCreateThread(input, nullptr)) {
        klog("[pectin:dsi] touch service unavailable\n");
        return;
    }
    klog("[pectin:dsi] %s started on I2C6 at 0x38\n", name);
}

} // namespace pectin::dsi
