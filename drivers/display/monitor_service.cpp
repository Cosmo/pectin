// SPDX-License-Identifier: MIT
#include "monitor_service.hpp"

#include "monitor_controller.hpp"
#include "service_class.hpp"
#include "uart_log.hpp"
#include "vc_mailbox.hpp"

namespace pectin::monitor_service {
namespace {

extern "C" {
IOService *kpi_IOService_getProvider(const IOService *);
IOReturn kpi_IOAVCreateSerializedDataFromObject(OSObject *, OSObject **);
}

// What IOKit.framework in 26B131 calls for IOAVServiceReadI2C, IOAVServiceWriteI2C and IOAVServiceCopyEDID.
enum Call : uint32_t { kReadI2C = 24, kWriteI2C = 25, kCopyEDID = 26 };
// IOKit.framework opens a service only if it is an IOAVService or has this property. Apps look for the name and for a
// monitor on an external port.
constexpr char kName[] = "DCPAVServiceProxy";
constexpr char kSupported[] = "IOAVServiceUserInterfaceSupported";
constexpr uint32_t kInstanceBytes = 0x180;

ServiceClass<kInstanceBytes> services{}, clients{};
FindPort find_port;
void (*base_dtor)(void *);

const OSMetaClass *service_meta(const void *) noexcept { return services.type.as_meta(); }
const OSMetaClass *client_meta(const void *) noexcept { return clients.type.as_meta(); }
OSObject *no_factory(const OSMetaClass *) noexcept { return nullptr; }
void no_dtor(void *) noexcept {}

IOReturn copy_edid(IOService *framebuffer, OSObject **out) noexcept {
    if (!out) return kIOReturnBadArgument;
    OSObject *edid = kpi_IORegistryEntry_copyProperty(reinterpret_cast<IORegistryEntry *>(framebuffer), "IODisplayEDID");
    if (!edid) return kIOReturnNotFound;
    const IOReturn status = kpi_IOAVCreateSerializedDataFromObject(edid, out);
    kpi_OSObject_release(edid);
    return status;
}

IOReturn call(void *self, uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *,
              void *) noexcept {
    if (!args) return kIOReturnBadArgument;
    auto *service = kpi_IOService_getProvider(static_cast<IOService *>(self));
    auto *framebuffer = service ? kpi_IOService_getProvider(service) : nullptr;
    uint32_t port = 0;
    if (!framebuffer || !find_port(framebuffer, port)) return kIOReturnNoDevice;
    if (selector == kCopyEDID) return copy_edid(framebuffer, args->structureVariableOutputData);
    if (selector != kReadI2C && selector != kWriteI2C) return kIOReturnUnsupported;

    if (!args->scalarInput || args->scalarInputCount != 2u) return kIOReturnBadArgument;
    const uint64_t target = args->scalarInput[0], offset = args->scalarInput[1];
    // The other addresses on these wires hold the EDID, which a write could destroy, and the link settings.
    if (target != mbox::kDdcCiAddress) return kIOReturnUnsupported;
    if (selector == kReadI2C) {
        uint8_t answer[monitor_controller::max_answer];
        const uint32_t count = args->structureOutputSize;
        if (!args->structureOutput || !count || count > sizeof answer) return kIOReturnBadArgument;
        if (!mbox::ddc_ci_receive(port, answer, count)) return kIOReturnIOError;
        mem_copy(args->structureOutput, answer, count);
        return kIOReturnSuccess;
    }
    // Apps pass the first byte of a message, the address of the sender, as an offset.
    uint8_t message[monitor_controller::max_message];
    const uint32_t count = args->structureInputSize;
    if (offset > 0xffu || !args->structureInput || !count || count >= sizeof message) return kIOReturnBadArgument;
    message[0] = static_cast<uint8_t>(offset);
    mem_copy(message + 1, args->structureInput, count);
    return mbox::ddc_ci_send(port, message, count + 1u) ? kIOReturnSuccess : kIOReturnIOError;
}

void client_delete(void *self) noexcept {
    base_dtor(self);
    kpi_IOFreeData(self, kInstanceBytes);
}

IOReturn client_close(void *self) noexcept {
    kpi_IOService_terminate(static_cast<IOService *>(self), 0u);
    return kIOReturnSuccess;
}

IOReturn open(void *self, task_t task, void *security, uint32_t type, OSDictionary *properties,
              IOUserClient **reply) noexcept {
    if (type) return kIOReturnBadArgument;
    return clients.open(static_cast<IOService *>(self), reply, [&](IOService *client) {
        return kpi_IOUserClient_initWithTask4(client, task, security, type, properties);
    });
}

IOReturn open4(void *self, task_t task, void *security, uint32_t type, IOUserClient **reply) noexcept {
    return open(self, task, security, type, nullptr, reply);
}

bool define_classes() noexcept {
    void *module = kpi_OSMetaClass_preModLoad("com.apple.driver.FairPlayIOKit");
    if (!module) return false;
    const bool named = services.type.init(kName, &kpi_gMetaClass_IOService, kInstanceBytes, no_factory) &&
                       clients.type.init("PectinMonitorClient", &kpi_gMetaClass_IOUserClient, kInstanceBytes, no_factory);
    if (kpi_OSMetaClass_postModLoad(module) != 0 || !named) return false;
    return services.prepare(kpi_vtable_IOService, kpi::kVtableSlotsIOService, [](uint64_t *methods) {
        set_vslot(methods, kpi::kSlotDtorD1, no_dtor);
        set_vslot(methods, kpi::kSlotDtorD0, no_dtor);
        set_vslot(methods, kpi::kSlotGetMetaClass, service_meta);
        set_vslot(methods, kpi::kSlotNewUserClient4, open4);
        set_vslot(methods, kpi::kSlotNewUserClient5, open);
    }) && clients.prepare(kpi_vtable_IOUserClient, kpi::kVtableSlotsIOUserClient, [](uint64_t *methods) {
        base_dtor = reinterpret_cast<void (*)(void *)>(methods[kpi::kSlotDtorD1]);
        set_vslot(methods, kpi::kSlotDtorD0, client_delete);
        set_vslot(methods, kpi::kSlotGetMetaClass, client_meta);
        set_vslot(methods, kpi::kSlotUCClientClose, client_close);
        set_vslot(methods, kpi::kSlotUCExternalMethod, call);
    });
}

} // namespace

void publish(IOService *framebuffer, FindPort find) noexcept {
    static bool defined = false;
    if (!defined) {
        find_port = find;
        defined = define_classes();
    }
    // Below the framebuffer, so that a search through the registry finds the two together.
    auto *node = defined ? services.create(kpi_IOService_ctor) : nullptr;
    if (!node || !kpi_IOService_init(node, nullptr)) {
        klog("[pectin:monitor] service failed: apps cannot control the monitor\n");
        return;
    }
    kpi_IORegistryEntry_setName(node, kName, nullptr);
    kpi_IORegistryEntry_setPropStr(node, "Location", "External");
    kpi_IORegistryEntry_setPropBool(node, kSupported, true);
    if (kpi_IOService_attach(node, framebuffer) && kpi_IOService_start(node, framebuffer))
        kpi_IOService_registerService(node, 0u);
}

} // namespace pectin::monitor_service
