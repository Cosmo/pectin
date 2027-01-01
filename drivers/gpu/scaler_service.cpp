/* The scaler of a Mac, for WindowServer.
 *
 * QuartzCore looks for a scaler in two cases. It offers HDR modes only on a Mac whose scaler processes HDR, and it
 * copies the picture of a mirrored display with it, scaled to the size of the other one. If it cannot open one, it
 * stops WindowServer. Pectin tells WindowServer that it runs on real hardware (kernel/runtime/vmm_identity.hpp), so it
 * looks for the class AppleM2ScalerCSCDriver. All other processes look for AppleM2ScalerParavirtDriver, the one of a
 * virtual machine. The service here is found as both.
 *
 * The Pi has no such unit that macOS could use, but its GPU does the same work. A thread of PectinMetal in
 * WindowServer takes the requests from here (graphics/metal/renderer/scaler.h), draws them and reports back. As with
 * Apple's fences, a swap that shows such a picture waits until it is there.
 *
 * It is there with an add-on too, as it is on every Mac: a virtual display, such as one for AirPlay, copies with nothing
 * else. It then says nothing of HDR, because an add-on's monitors have no HDR modes. */
#include "scaler_service.hpp"

#include "display_bcm2712.hpp"
#include "platform.hpp"
#include "scaler_protocol.h"
#include "service_class.hpp"
#include "uart_log.hpp"
#include "v3d_service.hpp"

namespace pectin::scaler {
namespace {

constexpr uint32_t kServiceBytes = 0x180u, kClientBytes = 0x200u, kStateOffset = 0x180u;
constexpr uint32_t kJobs = 8u;
constexpr uint32_t kThreadAbortsafe = 2u;
constexpr int kThreadAwakened = 0;

struct Connection { task_t task; void *port; };
Connection &connection(void *client) noexcept {
    return *reinterpret_cast<Connection *>(static_cast<uint8_t *>(client) + kStateOffset);
}

enum class Stage : uint32_t { free, waiting, taken, done };
struct Job {
    Stage stage;
    IOReturn result;
    void *client;              /* null: it is gone, nobody hears of the result */
    uint64_t reference[8];     /* OSAsyncReference64 */
    PectinScalerJob work;
};

ServiceClass<kServiceBytes> service{};
ServiceClass<kClientBytes> clients{};
IOLock *lock = nullptr;
void *worker = nullptr;        /* PectinMetal's connection */
uint32_t issued = 0u;
Job jobs[kJobs]{};

/* Under the lock. */
void finish(Job &job, IOReturn result) noexcept {
    if (job.client && !job.work.request.callback) {
        job.result = result;
        job.stage = Stage::done;   /* its caller sleeps in transform() */
        kpi_IOLockWakeup(lock, &job, false);
        return;
    }
    if (job.client && connection(job.client).port)
        (void)kpi_IOUserClient_sendAsyncResult64WithOptions(job.reference, result, &job.work.request.info, 1u, 0u);
    job.stage = Stage::free;
}

IOReturn transform(void *client, const PectinScalerRequest &request) noexcept {
    platform::ScopedIoLock guard(lock);
    if (!worker) return kIOReturnNotReady;
    Job *job = nullptr;
    for (auto &each : jobs) if (each.stage == Stage::free) job = &each;
    if (!job) return kIOReturnBusy;
    auto &mine = connection(client);
    job->client = client;
    mem_copy(&job->work.request, &request, sizeof(request));
    if (request.callback)
        kpi_IOUserClient_setAsyncReference64(job->reference, mine.port, request.callback, request.context, mine.task);
    job->work.number = ++issued;
    job->work.ticket = display::awaited_open(mine.task, request.destination);
    job->stage = Stage::waiting;
    kpi_IOLockWakeup(lock, &worker, true);
    if (request.callback) return kIOReturnSuccess;
    while (job->stage != Stage::done) {
        if (kpi_IOLockSleep(lock, job, kThreadAbortsafe) == kThreadAwakened) continue;
        if (job->stage == Stage::done) break;
        job->client = nullptr;
        return kIOReturnAborted;
    }
    job->stage = Stage::free;
    return job->result;
}

IOReturn take(void *client, PectinScalerJob &out) noexcept {
    platform::ScopedIoLock guard(lock);
    if (worker && worker != client) return kIOReturnBusy;
    worker = client;
    while (worker == client) {
        Job *next = nullptr;
        for (auto &each : jobs)
            if (each.stage == Stage::waiting && (!next || int32_t(each.work.number - next->work.number) < 0)) next = &each;
        if (next) {
            next->stage = Stage::taken;
            mem_copy(&out, &next->work, sizeof(out));
            return kIOReturnSuccess;
        }
        if (kpi_IOLockSleep(lock, &worker, kThreadAbortsafe) != kThreadAwakened) return kIOReturnAborted;
    }
    return kIOReturnNotOpen;
}

IOReturn done(void *client, uint32_t number, IOReturn result) noexcept {
    platform::ScopedIoLock guard(lock);
    if (worker != client) return kIOReturnNotPrivileged;
    for (auto &job : jobs) {
        if (job.stage != Stage::taken || job.work.number != number) continue;
        finish(job, result);
        return kIOReturnSuccess;
    }
    return kIOReturnNotFound;
}

IOReturn call(void *self, uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
              void *) noexcept {
    if (!args) return kIOReturnBadArgument;
    switch (selector) {
        case PECTIN_SCALER_TRANSFORM:
            if (!args->structureInput || args->structureInputSize != sizeof(PectinScalerRequest)) return kIOReturnBadArgument;
            return transform(self, *static_cast<const PectinScalerRequest *>(args->structureInput));
        case PECTIN_SCALER_PROPERTIES: return kIOReturnSuccess;
        case PECTIN_SCALER_TAKE:
            if (!args->structureOutput || args->structureOutputSize != sizeof(PectinScalerJob)) return kIOReturnBadArgument;
            return take(self, *static_cast<PectinScalerJob *>(args->structureOutput));
        case PECTIN_SCALER_DONE:
            if (!args->scalarInput || args->scalarInputCount != 2u) return kIOReturnBadArgument;
            return done(self, uint32_t(args->scalarInput[0]), IOReturn(args->scalarInput[1]));
        default: return kIOReturnUnsupported;
    }
}

IOReturn set_port(void *self, void *port, uint32_t, uint32_t) noexcept {
    kpi_IOLockLock(lock);
    void *old = connection(self).port;
    connection(self).port = port;
    kpi_IOLockUnlock(lock);
    if (old) kpi_ipc_port_release_send(old);
    return kIOReturnSuccess;
}

void disconnect(void *self) noexcept {
    kpi_IOLockLock(lock);
    for (auto &job : jobs) {
        if (job.client == self && job.stage != Stage::free && job.stage != Stage::done) {
            if (!job.work.request.callback) {
                finish(job, kIOReturnAborted);
            } else {
                job.client = nullptr;
                if (job.stage == Stage::waiting) job.stage = Stage::free;
            }
        }
        if (worker == self && (job.stage == Stage::waiting || job.stage == Stage::taken)) finish(job, kIOReturnNotReady);
    }
    if (worker == self) {
        worker = nullptr;
        kpi_IOLockWakeup(lock, &worker, false);
    }
    kpi_IOLockUnlock(lock);
    (void)set_port(self, nullptr, 0u, 0u);
}
/* Also called when the process ends. */
IOReturn close(void *self) noexcept {
    disconnect(self);
    kpi_IOService_terminate(static_cast<IOService *>(self), 0u);
    return kIOReturnSuccess;
}
void destroy(void *self) noexcept {
    disconnect(self);
    reinterpret_cast<void (*)(void *)>(kpi_vtable_IOUserClient[2 + kpi::kSlotDtorD1])(self);
    kpi_IOFreeData(self, kClientBytes);
}

/* Unlike Apple: only WindowServer, so that every other program keeps to the GPU. */
IOReturn open(void *self, task_t task, void *security, uint32_t type, OSDictionary *properties,
              IOUserClient **reply) noexcept {
    if (!v3d_svc::called_by_window_server()) return kIOReturnUnsupported;
    return clients.open(static_cast<IOService *>(self), reply, [&](IOService *client) noexcept {
        connection(client).task = task;
        return kpi_IOUserClient_initWithTask4(client, task, security, type, properties);
    });
}
IOReturn open_basic(void *self, task_t task, void *security, uint32_t type, IOUserClient **reply) noexcept {
    return open(self, task, security, type, nullptr, reply);
}

const OSMetaClass *service_meta(void *) noexcept { return service.type.as_meta(); }
const OSMetaClass *client_meta(void *) noexcept { return clients.type.as_meta(); }
OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }

/* WindowServer's sandbox opens only clients whose class it knows. It knows the scaler's by the prefix IOSurface, and
 * Apple's own IOSurfaceAcceleratorClient is already there. */
bool prepare_classes() noexcept {
    /* Its classes exist once it is loaded. It finds no hardware here, and nothing else in the kernel looks for it. */
    const auto *apple = &kpi_gMetaClass_AppleM2ScalerCSCDriver;
    if (kpi_OSKextLoadKextWithIdentifier("com.apple.driver.AppleM2ScalerCSCDriver") ||
        !*reinterpret_cast<const volatile uint64_t *>(apple)) return false;
    void *module = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!module) return false;
    const bool ready = service.type.init("AppleM2ScalerParavirtDriver", apple, kServiceBytes, no_factory) &&
                       clients.type.init("IOSurfaceScalerClient", &kpi_gMetaClass_IOUserClient, kClientBytes, no_factory);
    if (kpi_OSMetaClass_postModLoad(module) || !ready) return false;
    return service.prepare(kpi_vtable_IOService, kpi::kVtableSlotsIOService, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotGetMetaClass, service_meta);
        set_vslot(methods, kpi::kSlotNewUserClient5, open);
        set_vslot(methods, kpi::kSlotNewUserClient4, open_basic);
    }) && clients.prepare(kpi_vtable_IOUserClient, kpi::kVtableSlotsIOUserClient, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotDtorD0, destroy);
        set_vslot(methods, kpi::kSlotGetMetaClass, client_meta);
        set_vslot(methods, kpi::kSlotUCClientClose, close);
        set_vslot(methods, kpi::kSlotUCExternalMethod, call);
        set_vslot(methods, kpi::kSlotUCRegisterNotificationPort, set_port);
    });
}

}  // namespace

void publish(IOService *resources, bool hdr) noexcept {
    lock = kpi_IOLockAlloc();
    if (!lock || !prepare_classes()) {
        klog("[pectin:scaler] no scaler for mirrored displays\n");
        return;
    }
    auto *node = service.create(kpi_IOService_ctor);
    if (!node || !kpi_IOService_init(node, nullptr)) return;
    kpi_IORegistryEntry_setName(node, "AppleM2ScalerParavirtDriver", nullptr);
    if (OSDictionary *can = kpi_OSDictionary_withCapacity(3u)) {
        kpi_OSDictionary_setObject(can, "IOSurfaceAcceleratorCapabilitiesHDR", kpi_OSBoolean_withBoolean(hdr));
        /* As on a Mac with M5. Without them QuartzCore enlarges at most 4 times, and a 4K monitor that mirrors a
         * display of less than 960x540 gets no picture at all. */
        if (OSObject *times = kpi_OSNumber_withNumber(8u, 32u)) {
            kpi_OSDictionary_setObject(can, "IOSurfaceAcceleratorCapabilitiesMaxHUpscale", times);
            kpi_OSDictionary_setObject(can, "IOSurfaceAcceleratorCapabilitiesMaxVUpscale", times);
            kpi_OSObject_release(times);
        }
        kpi_IORegistryEntry_setPropObj(node, "IOSurfaceAcceleratorCapabilitiesDict", reinterpret_cast<OSObject *>(can));
        kpi_OSObject_release(reinterpret_cast<const OSObject *>(can));
    }
    if (!kpi_IOService_attach(node, resources)) return;
    if (!kpi_IOService_start(node, resources)) klog("[pectin:scaler] registry node start returned false\n");
    kpi_IOService_registerService(node, 0u);
}

}  // namespace pectin::scaler
