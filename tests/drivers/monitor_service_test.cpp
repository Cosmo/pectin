// What apps such as BetterDisplay see of the service for a monitor's controls.
#include "monitor_service.cpp"

#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

using namespace pectin;
using namespace pectin::monitor_service;

namespace {

int framebuffers[2], edid, serialized;
bool connected[2] = {true, true}, answers = true;
std::map<const void *, IOService *> parents;
std::map<const void *, std::string> names, locations;
std::vector<IOService *> published;
unsigned freed, used_port, released;
std::vector<uint8_t> sent;

IOService *framebuffer(int n) { return reinterpret_cast<IOService *>(&framebuffers[n]); }

bool find(const IOService *self, uint32_t &port) noexcept {
    const int n = self == framebuffer(1);
    port = n ? 0 : 1; // the first display can be on the second port
    return connected[n];
}

IOReturn ask(void *client, uint32_t selector, IOExternalMethodArguments args) {
    return call(client, selector, &args, nullptr, nullptr, nullptr);
}

IOReturn write(void *client, uint64_t target, uint64_t offset, const void *bytes, uint32_t count) {
    const uint64_t numbers[] = {target, offset};
    IOExternalMethodArguments args{};
    args.scalarInput = numbers;
    args.scalarInputCount = 2;
    args.structureInput = bytes;
    args.structureInputSize = count;
    return ask(client, kWriteI2C, args);
}

IOReturn read(void *client, uint64_t target, void *out, uint32_t count) {
    const uint64_t numbers[] = {target, 0};
    IOExternalMethodArguments args{};
    args.scalarInput = numbers;
    args.scalarInputCount = 2;
    args.structureOutput = out;
    args.structureOutputSize = count;
    return ask(client, kReadI2C, args);
}

} // namespace

struct pectin::OSMetaClass {};
const OSMetaClass kpi_gMetaClass_IOService{}, kpi_gMetaClass_IOUserClient{};
const uint64_t kpi_vtable_OSMetaClass[kpi::kVtableSlotsOSMetaClass + 2]{};
const uint64_t kpi_vtable_IOService[kpi::kVtableSlotsIOService + 2]{};
extern const uint64_t kpi_vtable_IOUserClient[kpi::kVtableSlotsIOUserClient + 2] = {0, 0, 1};

namespace pectin::mbox {
bool ddc_ci_send(uint32_t port, const uint8_t *bytes, uint32_t count) noexcept {
    used_port = port;
    sent.assign(bytes, bytes + count);
    return answers;
}
bool ddc_ci_receive(uint32_t port, uint8_t *out, uint32_t count) noexcept {
    used_port = port;
    memset(out, 0x6e, count);
    return answers;
}
}

extern "C" {
void *kpi_IOMallocData(size_t n) { return malloc(n); }
void kpi_IOFreeData(void *p, size_t) { ++freed; free(p); }
void *kpi_OSMetaClass_preModLoad(const char *) { return &edid; }
int kpi_OSMetaClass_postModLoad(void *) { return 0; }
void kpi_OSMetaClass_ctor(OSMetaClass *, const char *, const OSMetaClass *, unsigned) {}
void kpi_OSMetaClass_instanceConstructed(const OSMetaClass *) {}
void kpi_IOService_ctor(IOService *, const OSMetaClass *) {}
void kpi_IOUserClient_ctor(void *, const OSMetaClass *) {}
bool kpi_IOService_init(IOService *, OSDictionary *) { return true; }
bool kpi_IOUserClient_initWithTask4(void *, task_t, void *, uint32_t, OSDictionary *) { return true; }
bool kpi_IOService_attach(IOService *self, IOService *provider) { return parents[self] = provider, true; }
bool kpi_IOService_start(IOService *, IOService *) { return true; }
bool kpi_IOService_terminate(IOService *, IOOptionBits) { return true; }
IOService *kpi_IOService_getProvider(const IOService *self) { return parents[self]; }
void kpi_IOService_registerService(IOService *node, IOOptionBits) { published.push_back(node); }
void kpi_IORegistryEntry_setName(void *self, const char *name, const IORegistryPlane *) { names[self] = name; }
bool kpi_IORegistryEntry_setPropStr(void *self, const char *key, const char *value) {
    return assert(!strcmp(key, "Location")), locations[self] = value, true;
}
bool kpi_IORegistryEntry_setPropBool(void *, const char *key, bool value) { return assert(!strcmp(key, kSupported) && value), true; }
OSObject *kpi_IORegistryEntry_copyProperty(const IORegistryEntry *, const char *key) {
    return assert(!strcmp(key, "IODisplayEDID")), reinterpret_cast<OSObject *>(&edid);
}
IOReturn kpi_IOAVCreateSerializedDataFromObject(OSObject *object, OSObject **out) {
    assert(object == reinterpret_cast<OSObject *>(&edid));
    *out = reinterpret_cast<OSObject *>(&serialized);
    return kIOReturnSuccess;
}
void kpi_OSObject_release(const OSObject *object) { released += object == reinterpret_cast<OSObject *>(&edid); }
void pectin_darwin_iolog_tramp(const char *, const uint64_t *, size_t) {}
}

int main() {
    publish(framebuffer(0), find);
    publish(framebuffer(1), find);
    assert(published.size() == 2 && published[0] != published[1]);
    void *client[2]{};
    for (int n = 0; n < 2; ++n) {
        assert(names[published[n]] == "DCPAVServiceProxy" && locations[published[n]] == "External");
        assert(parents[published[n]] == framebuffer(n));
        IOUserClient *opened = nullptr;
        assert(monitor_service::open(published[n], nullptr, nullptr, 1, nullptr, &opened) == kIOReturnBadArgument && !opened);
        assert(monitor_service::open(published[n], nullptr, nullptr, 0, nullptr, &opened) == kIOReturnSuccess && opened);
        client[n] = opened;
    }

    // Brightness 50, on the port of each display.
    const uint8_t brightness[] = {0x84, 0x03, 0x10, 0x00, 0x32, 0x9a};
    for (int n = 0; n < 2; ++n) {
        assert(write(client[n], 0x37, 0x51, brightness, sizeof brightness) == kIOReturnSuccess);
        assert(used_port == (n ? 0u : 1u));
        assert((sent == std::vector<uint8_t>{0x51, 0x84, 0x03, 0x10, 0x00, 0x32, 0x9a}));
    }
    uint8_t answer[12] = {};
    assert(read(client[0], 0x37, answer, 11) == kIOReturnSuccess && used_port == 1 && answer[10] == 0x6e && !answer[11]);

    // Nothing else on the wires, and nothing longer than the hardware takes.
    sent.clear();
    for (uint64_t target : {0x50ull, 0x54ull, 0x137ull, 0x100000037ull}) {
        assert(write(client[0], target, 0, brightness, 1) == kIOReturnUnsupported);
        assert(read(client[0], target, answer, 1) == kIOReturnUnsupported);
    }
    uint8_t large[4096] = {};
    assert(write(client[0], 0x37, 0x51, large, 32) == kIOReturnBadArgument);
    assert(write(client[0], 0x37, 0x51, large, 0) == kIOReturnBadArgument);
    assert(write(client[0], 0x37, 0x151, large, 1) == kIOReturnBadArgument);
    assert(write(client[0], 0x37, 0x51, nullptr, 4) == kIOReturnBadArgument);
    assert(read(client[0], 0x37, large, 129) == kIOReturnBadArgument);
    assert(read(client[0], 0x37, nullptr, 4) == kIOReturnBadArgument);
    assert(ask(client[0], kReadI2C, {}) == kIOReturnBadArgument && ask(client[0], kWriteI2C, {}) == kIOReturnBadArgument);
    assert(ask(client[0], 0, {}) == kIOReturnUnsupported && sent.empty());
    assert(write(client[0], 0x37, 0x51, large, 31) == kIOReturnSuccess && sent.size() == 32);

    OSObject *object = nullptr;
    IOExternalMethodArguments args{};
    assert(ask(client[0], kCopyEDID, args) == kIOReturnBadArgument);
    args.structureVariableOutputData = &object;
    assert(ask(client[0], kCopyEDID, args) == kIOReturnSuccess);
    assert(object == reinterpret_cast<OSObject *>(&serialized) && released == 1);

    // A silent monitor, and none at all.
    answers = false;
    assert(read(client[0], 0x37, answer, 11) == kIOReturnIOError);
    assert(write(client[0], 0x37, 0x51, brightness, sizeof brightness) == kIOReturnIOError);
    answers = true;
    connected[0] = false;
    assert(read(client[0], 0x37, answer, 11) == kIOReturnNoDevice);
    assert(read(client[1], 0x37, answer, 11) == kIOReturnSuccess);

    base_dtor = [](void *) {};
    for (auto *c : client) client_delete(c);
    assert(freed == 2);
    for (auto *node : published) free(node);
}
