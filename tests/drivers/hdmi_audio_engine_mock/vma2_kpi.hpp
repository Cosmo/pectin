// SPDX-License-Identifier: MIT
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>

namespace pectin {
struct OSObject; struct OSMetaClass { uint32_t unused; };
struct IOLock { bool held; }; struct OSDictionary; struct OSArray; struct OSNumber;
struct IOService; struct IOBufferMemoryDescriptor;
using IOReturn = int32_t;
inline constexpr IOReturn kIOReturnSuccess = 0, kIOReturnError = static_cast<IOReturn>(0xe00002bcu),
    kIOReturnNoMemory = static_cast<IOReturn>(0xe00002bdu), kIOReturnNoResources = static_cast<IOReturn>(0xe00002beu),
    kIOReturnBadArgument = static_cast<IOReturn>(0xe00002c2u), kIOReturnUnsupported = static_cast<IOReturn>(0xe00002c7u),
    kIOReturnIOError = static_cast<IOReturn>(0xe00002cau), kIOReturnBusy = static_cast<IOReturn>(0xe00002d5u);
inline constexpr uint32_t kIODirectionInOut = 3, kHostPageSize = 16384;

namespace kpi {
enum : uint32_t {
    kSlotDtorD0, kSlotGetMetaClass, kSlotFree, kSlotStop, kSlotAudioDeviceInitHardware, kSlotAudioEngineInitHardware,
    kSlotAudioCurrentFrame, kSlotAudioHiRes, kSlotAudioStartEngine, kSlotAudioStartClient, kSlotAudioIncrementClients,
    kSlotAudioStopEngine, kSlotAudioFormat, kSlotAudioFormatExtended, kSlotAudioClip, kSlotAudioErase,
    kSlotAudioConvertInput,
    kVtableSlotsIOAudioDevice, kVtableSlotsIOAudioEngine = kVtableSlotsIOAudioDevice
};
}

// The Pi's 54 MHz timer.
constexpr uint64_t to_ns(uint64_t ticks) { return static_cast<uint64_t>(static_cast<__uint128_t>(ticks) * 1000 / 54); }
constexpr uint64_t to_ticks(uint64_t ns) { return static_cast<uint64_t>(static_cast<__uint128_t>(ns) * 54 / 1000); }

inline void mem_zero(void *p, size_t n) noexcept { std::memset(p, 0, n); }
inline void mem_copy(void *to, const void *from, size_t n) noexcept { std::memcpy(to, from, n); }
template<class... Args> void klog(const char *, Args...) noexcept {}
namespace uartlog {
template<class... Args> void log(const char *, Args...) noexcept {}
inline bool ready() noexcept { return false; }
}

// The methods of a class. An empty slot stands for the method of IOAudioFamily.
inline uint64_t mock_vtable[kpi::kVtableSlotsIOAudioEngine];
inline uint64_t *clone_vtable(const uint64_t *, uint32_t) noexcept {
    return static_cast<uint64_t *>(std::calloc(kpi::kVtableSlotsIOAudioEngine, sizeof(uint64_t)));
}
template<class Fn> void set_vslot(uint64_t *table, uint32_t slot, Fn method) noexcept {
    table[slot] = reinterpret_cast<uint64_t>(+method);
}
void install_vptr(void *object, const uint64_t *table) noexcept;
struct CustomMetaClass {
    uint64_t storage[8];
    OSMetaClass *as_meta() noexcept { return reinterpret_cast<OSMetaClass *>(storage); }
    bool init(const char *, const OSMetaClass *, uint32_t, OSObject *(*)(const OSMetaClass *)) noexcept { return true; }
};

extern "C" {
inline void kpi_absolutetime_to_nanoseconds(uint64_t ticks, uint64_t *ns) { *ns = to_ns(ticks); }
inline void kpi_nanoseconds_to_absolutetime(uint64_t ns, uint64_t *ticks) { *ticks = to_ticks(ns); }
inline std::map<void *, size_t> g_allocated;
inline void *kpi_IOMallocData(size_t size) {
    void *data = std::malloc(size);
    g_allocated[data] = size;
    return data;
}
inline void kpi_IOFreeData(void *data, size_t size) {
    assert(g_allocated.at(data) == size);
    g_allocated.erase(data);
    std::free(data);
}
void kpi_OSObject_release(const OSObject *);
void kpi_IOService_terminate(IOService *, uint32_t);
inline IOLock *kpi_IOLockAlloc() { static IOLock lock; return &lock; }
inline void kpi_IOLockLock(IOLock *lock) { assert(!lock->held); lock->held = true; }
inline void kpi_IOLockUnlock(IOLock *lock) { assert(lock->held); lock->held = false; }
inline int kpi_IOLockSleep(IOLock *, void *, uint32_t) { std::abort(); }
inline void kpi_IOLockWakeup(IOLock *lock, void *, bool) { assert(lock->held); }
inline void *kpi_IOCreateThread(void (*)(void *), void *) { return mock_vtable; }
inline void kpi_OSMetaClass_instanceConstructed(const OSMetaClass *) {}
inline int kpi_OSKextLoadKextWithIdentifier(const char *) { return 0; }
inline void *kpi_OSMetaClass_preModLoad(const char *) { return mock_vtable; }
inline int kpi_OSMetaClass_postModLoad(void *) { return 0; }
inline IOService *kpi_IOService_getResourceService() { return reinterpret_cast<IOService *>(mock_vtable); }
bool kpi_IOService_attach(IOService *, IOService *);
void kpi_IOService_registerService(IOService *, uint32_t);
inline void kpi_IORegistryEntry_setName(void *, const char *, const void *) {}
void kpi_IORegistryEntry_setLocation(void *, const char *, const void *);
inline void kpi_IORegistryEntry_setPropStr(void *, const char *, const char *) {}
inline bool kpi_IORegistryEntry_setPropObj(void *, const char *, OSObject *) { return true; }
inline OSArray *kpi_OSArray_withCapacity(uint32_t) { return nullptr; }
inline OSNumber *kpi_OSNumber_withNumber(uint64_t, uint32_t) { return nullptr; }
inline bool kpi_OSArray_setObject(OSArray *, OSNumber *) { return true; }
IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_withOptions(uint32_t, size_t bytes, size_t);
inline void *kpi_IOBufferMemoryDescriptor_getBytesNoCopy(IOBufferMemoryDescriptor *memory) { return memory; }
}
}
