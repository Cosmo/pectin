#include "watchdog_service.hpp"

#include "service_class.hpp"
#include "uart_log.hpp"
#include "vma2_kpi.hpp"
#include "watchdog_checkins.hpp"

namespace pectin::watchdog {
namespace {

/* watchdogd's calls. It aborts if one of them fails, and launchd panics when it keeps aborting.
 * 6 to 8 are only for Apple's own tests. */
enum Call : uint32_t {
    kIsEnabled = 0, kCheckIn = 1, kPanic = 2, kDisable = 3, kEnable = 4, kIsDefanged = 5, kWaitsForDrivers = 9,
};
inline constexpr uint32_t kDaemonClient = 1;
inline constexpr uint32_t kReasonBytes = 2048;
inline constexpr uint32_t kInstanceBytes = 0x180;

ServiceClass<kInstanceBytes> service{}, clients{};
Checkins checkins;
void *connected;        /* one client at a time */
void (*base_dtor)(void *);

const OSMetaClass *service_meta(const void *) noexcept { return service.type.as_meta(); }
const OSMetaClass *client_meta(const void *) noexcept { return clients.type.as_meta(); }
OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }
void no_dtor(void *) noexcept {}

void disconnect(void *client) noexcept {
    __atomic_compare_exchange_n(&connected, &client, nullptr, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

IOReturn call(void *, uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
              void *) noexcept {
    if (!args) return kIOReturnBadArgument;
    const bool number = args->scalarOutput && args->scalarOutputCount == 1u;
    switch (selector) {
        case kIsEnabled:
            if (!number) return kIOReturnBadArgument;
            args->scalarOutput[0] = checkins.enabled();
            return kIOReturnSuccess;
        case kCheckIn:
            checkins.check_in(now_usec());
            return kIOReturnSuccess;
        case kPanic:
            if (!args->structureInput || args->structureInputSize != kReasonBytes) return kIOReturnBadArgument;
            panic("userspace watchdog timeout: %.*s", kReasonBytes, args->structureInput);
        case kDisable:
            checkins.disable();
            return kIOReturnSuccess;
        case kEnable:
            checkins.enable(now_usec());
            return kIOReturnSuccess;
        case kIsDefanged:
            if (!number) return kIOReturnBadArgument;
            args->scalarOutput[0] = 0u;
            return kIOReturnSuccess;
        case kWaitsForDrivers: {
            /* Whether to panic if drivers are still starting after 60 seconds. Not on a Pi: hardware
             * that Apple never tested could restart it over and over. */
            if (!args->structureOutput || args->structureOutputSize != 2u) return kIOReturnBadArgument;
            auto *answer = static_cast<uint8_t *>(args->structureOutput);
            answer[0] = answer[1] = 0u;
            return kIOReturnSuccess;
        }
        default:
            return kIOReturnUnsupported;
    }
}

void client_dtor(void *self) noexcept {
    disconnect(self);
    base_dtor(self);
}

void client_delete(void *self) noexcept {
    client_dtor(self);
    kpi_IOFreeData(self, kInstanceBytes);
}

IOReturn client_close(void *self) noexcept {
    disconnect(self);
    kpi_IOService_terminate(static_cast<IOService *>(self), 0u);
    return kIOReturnSuccess;
}

bool is_watchdogd(task_t task, void *security) noexcept {
    if (kpi_IOUserClient_clientHasPrivilege(security, "root") != kIOReturnSuccess) return false;
    OSObject *entitled = kpi_IOUserClient_copyClientEntitlement(task, "com.apple.private.iowatchdog.user-access");
    if (!entitled) return false;
    const bool yes = entitled == kpi_OSBoolean_withBoolean(true);
    kpi_OSObject_release(entitled);
    return yes;
}

IOReturn open(void *self, task_t task, void *security, uint32_t type, OSDictionary *properties,
              IOUserClient **reply) noexcept {
    if (type != kDaemonClient) return kIOReturnBadArgument;
    if (!is_watchdogd(task, security)) return kIOReturnNotPrivileged;
    bool busy = false;
    const IOReturn status = clients.open(static_cast<IOService *>(self), reply, [&](IOService *client) {
        if (!kpi_IOUserClient_initWithTask4(client, task, security, type, properties)) return false;
        void *nobody = nullptr;
        busy = !__atomic_compare_exchange_n(&connected, &nobody, client, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        return !busy;
    });
    return busy ? kIOReturnExclusiveAccess : status;
}

IOReturn open4(void *self, task_t task, void *security, uint32_t type, IOUserClient **reply) noexcept {
    return open(self, task, security, type, nullptr, reply);
}

bool define_classes() noexcept {
    void *module = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!module) return false;
    /* launchd and watchdogd look for this class name. */
    const bool named = service.type.init("IOWatchdog", &kpi_gMetaClass_IOService, kInstanceBytes, no_factory) &&
                       clients.type.init("PectinWatchdogClient", &kpi_gMetaClass_IOUserClient, kInstanceBytes, no_factory);
    if (kpi_OSMetaClass_postModLoad(module) != 0 || !named) return false;
    return service.prepare(kpi_vtable_IOService, kpi::kVtableSlotsIOService, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotDtorD1, no_dtor);
        set_vslot(methods, kpi::kSlotDtorD0, no_dtor);
        set_vslot(methods, kpi::kSlotGetMetaClass, service_meta);
        set_vslot(methods, kpi::kSlotNewUserClient4, open4);
        set_vslot(methods, kpi::kSlotNewUserClient5, open);
    }) && clients.prepare(kpi_vtable_IOUserClient, kpi::kVtableSlotsIOUserClient, [](uint64_t *methods) {
        base_dtor = reinterpret_cast<void (*)(void *)>(methods[kpi::kSlotDtorD1]);
        set_vslot(methods, kpi::kSlotDtorD1, client_dtor);
        set_vslot(methods, kpi::kSlotDtorD0, client_delete);
        set_vslot(methods, kpi::kSlotGetMetaClass, client_meta);
        set_vslot(methods, kpi::kSlotUCClientClose, client_close);
        set_vslot(methods, kpi::kSlotUCExternalMethod, call);
    });
}

/* Whether stage 1 found the marker of the hardware watchdog (kernel/image.py). */
bool reset_by_watchdog() noexcept {
    IORegistryEntry *chosen = kpi_IOBSDRegistryEntryForDeviceTree("/chosen");
    if (!chosen) return false;
    OSObject *property = kpi_IORegistryEntry_copyProperty(chosen, "pectin-watchdog-reset");
    kpi_OSObject_release(reinterpret_cast<const OSObject *>(chosen));
    if (!property) return false;
    uint32_t found = 0;
    if (kpi_OSMetaClassBase_metaCast(property, "OSData")) {
        const auto *data = reinterpret_cast<const OSData *>(property);
        if (kpi_OSData_getLength(data) == sizeof found) mem_copy(&found, kpi_OSData_getBytesNoCopy(data), sizeof found);
    }
    kpi_OSObject_release(property);
    return found;
}

/* What Apple's DumpPanic expects from a Mac's power chip after such a reset: one failure, no panic, the
 * fault "wdog" and a stage after startup. It then writes a ResetCounter report and one that names the
 * watchdog. */
void report_reset(IOService *node) noexcept {
    auto *faults = kpi_OSArray_withCapacity(1u);
    auto *fault = kpi_OSString_withCString("wdog");
    if (faults && fault && kpi_OSArray_setObject(faults, fault))
        kpi_IORegistryEntry_setPropObj(node, "IOPMUBootFaultInfo", reinterpret_cast<OSObject *>(faults));
    if (fault) kpi_OSObject_release(fault);
    if (faults) kpi_OSObject_release(reinterpret_cast<const OSObject *>(faults));
    kpi_IORegistryEntry_setPropU64(node, "IOPMUBootErrorPanicCount", 0u, 32u);
    kpi_IORegistryEntry_setPropU64(node, "IOPMUBootErrorFailCount", 1u, 32u);
    kpi_IORegistryEntry_setPropU64(node, "IOPMUBootErrorStage", 0xfeu, 32u);
    kpi_IORegistryEntry_setPropU64(node, "IOPMUBootErrorAppName", 0u, 32u);
    klog("[pectin:watchdog] restarted the Pi after macOS froze: macOS saves a report\n");
}

}  // namespace

void publish_service() noexcept {
    auto *resources = kpi_IOService_getResourceService();
    auto *node = resources && define_classes() ? service.create(kpi_IOService_ctor) : nullptr;
    if (!node || !kpi_IOService_init(node, nullptr)) {
        klog("[pectin:watchdog] service failed: a frozen desktop won't restart the Pi\n");
        return;
    }
    kpi_IORegistryEntry_setName(node, "IOWatchdog", nullptr);
    /* watchdogd aborts without an entry for the chip that controls a Mac's power. On the Pi, the
     * same block does both. */
    kpi_IORegistryEntry_setPropU64(node, "IOPMUPrimary", 1u, 32u);
    if (reset_by_watchdog()) report_reset(node);
    if (kpi_IOService_attach(node, resources) && kpi_IOService_start(node, resources))
        kpi_IOService_registerService(node, 0);
}

void start_by(uint64_t deadline) noexcept { checkins.start_by(deadline); }

bool never_started() noexcept { return checkins.never_started(now_usec()); }

void enforce_checkins() noexcept {
    const uint64_t now = now_usec();
    if (!checkins.overdue(now, {})) return;
    uint64_t disk_ns = 0;
    kpi_absolutetime_to_nanoseconds(kpi_vfs_last_completion_time(), &disk_ns);
    const Shutdown shutdown{kpi_IOPMRootDomainGetWillShutdown(),
                            kpi_vfs_shutdown_in_progress() || kpi_vfs_shutdown_finished(), disk_ns / 1000u};
    if (const uint64_t seconds = checkins.overdue(now, shutdown))
        panic("watchdog timeout: no checkins from watchdogd in %llu seconds (%llu total checkins since monitoring "
              "last enabled)%s", seconds, checkins.count(), shutdown.started ? ", shutdown in progress" : "");
}

}  // namespace pectin::watchdog
