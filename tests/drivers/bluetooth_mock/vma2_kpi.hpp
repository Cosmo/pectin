// SPDX-License-Identifier: MIT
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

// Enough of the kernel to run the Bluetooth port and its worker on one thread.
// Whatever would block throws, so the caller gets control back.
namespace pectin {
struct Blocked {};
struct OSObject {};
struct OSMetaClass : OSObject {};
struct OSData : OSObject {};
struct IORegistryEntry : OSObject {};
struct IOService : IORegistryEntry {};
struct IOLock { bool held; };
struct IOSimpleLock { bool held; };
using IOReturn = int;
inline constexpr IOReturn kIOReturnSuccess = 0, kIOReturnBadArgument = 1, kIOReturnExclusiveAccess = 2,
                          kIOReturnNotOpen = 3, kIOReturnAborted = 4;
inline constexpr int kThreadWaiting = -1;

inline const char *process = "bluetoothd";
inline uint64_t clock_ns = 1000000000;
void time_passes();
inline void (*while_asleep)(); // Runs instead of a wait without a deadline.

struct MmioRegion {
    bool map(uint64_t, size_t) noexcept { return true; }
    uint32_t rd32(uint32_t offset) const noexcept;
    void wr32(uint32_t offset, uint32_t value) const noexcept;
};

template<class... Args> void klog(const char *, Args...) {}
inline void mem_zero(void *p, size_t n) { std::memset(p, 0, n); }
inline void mem_copy(void *to, const void *from, size_t n) { std::memcpy(to, from, n); }
inline uint64_t now_usec() { return clock_ns / 1000; }
inline void udelay(uint32_t us) { clock_ns += us * 1000ull; }

inline void kpi_IOLockLock(IOLock *l) { assert(!l->held); l->held = true; }
inline void kpi_IOLockUnlock(IOLock *l) { assert(l->held); l->held = false; time_passes(); }
inline int kpi_IOLockSleep(IOLock *l, void *, uint32_t) {
    if (while_asleep) return while_asleep(), 0;
    l->held = false;
    throw Blocked{};
}
inline int kpi_IOLockSleepDeadline(IOLock *l, void *, uint64_t, uint32_t) { l->held = false; throw Blocked{}; }
inline void kpi_IOLockWakeup(IOLock *, void *, bool) {}
inline void kpi_IOSimpleLockLock(IOSimpleLock *l) { assert(!l->held); l->held = true; }
inline void kpi_IOSimpleLockUnlock(IOSimpleLock *l) { assert(l->held); l->held = false; }
inline bool kpi_ml_set_interrupts_enabled(bool) { return true; }
inline void kpi_clock_get_uptime(uint64_t *now) { *now = clock_ns; }
inline void kpi_nanoseconds_to_absolutetime(uint64_t ns, uint64_t *out) { *out = ns; }
inline int kpi_assert_wait_deadline(void *, uint32_t, uint64_t) { return kThreadWaiting; }
inline int kpi_thread_block(void (*)(void *, int)) { throw Blocked{}; }
inline int kpi_thread_wakeup_prim(void *, bool, int) { return 0; }
inline void kpi_proc_selfname(char *name, int size) { std::strncpy(name, process, size - 1); }
inline void kpi_IOSleep(uint32_t ms) { clock_ns += ms * 1000000ull; }

// Startup and registration are compiled but not run.
inline IOLock *kpi_IOLockAlloc() { std::abort(); }
inline IOSimpleLock *kpi_IOSimpleLockAlloc() { std::abort(); }
inline void *kpi_IOMallocData(size_t) { std::abort(); }
inline void *kpi_IOCreateThread(void (*)(void *), void *) { std::abort(); }
inline IORegistryEntry *kpi_IOBSDRegistryEntryForDeviceTree(const char *) { std::abort(); }
inline OSObject *kpi_IORegistryEntry_copyProperty(IORegistryEntry *, const char *) { std::abort(); }
inline void kpi_IORegistryEntry_setName(IOService *, const char *, const void *) {}
inline void kpi_IORegistryEntry_setPropStr(IOService *, const char *, const char *) {}
inline void kpi_IORegistryEntry_setPropU64(void *, const char *, uint64_t, uint32_t) {}
inline bool kpi_IOService_attach(IOService *, IOService *) { std::abort(); }
inline bool kpi_IOService_init(IOService *, void *) { std::abort(); }
inline IOService *kpi_IOService_getResourceService() { std::abort(); }
inline void kpi_IOService_registerService(IOService *, uint32_t) {}
inline IOReturn kpi_IOService_enableInterrupt(IOService *, int) { std::abort(); }
inline IOReturn kpi_IOService_unregisterInterrupt(IOService *, int) { std::abort(); }
inline IOReturn kpi_IOService_registerInterrupt(IOService *, int, OSObject *,
                                                void (*)(OSObject *, void *, IOService *, int), void *) { std::abort(); }
inline const void *kpi_OSData_getBytesNoCopy(const OSData *) { std::abort(); }
inline uint32_t kpi_OSData_getLength(const OSData *) { std::abort(); }
inline OSObject *kpi_OSMetaClassBase_metaCast(const OSObject *, const char *) { std::abort(); }
inline void kpi_OSObject_release(const OSObject *) {}
inline void *kpi_OSMetaClass_preModLoad(const char *) { std::abort(); }
inline void kpi_OSMetaClass_postModLoad(void *) {}
inline void kpi_OSMetaClass_instanceConstructed(const OSMetaClass *) {}
inline OSMetaClass kpi_gMetaClass_IORS232SerialStreamSync;
inline uint64_t kpi_vtable_IORS232SerialStreamSync[1];
inline void kpi_IORS232SerialStreamSync_ctor(void *, const OSMetaClass *) {}

struct CustomMetaClass {
    OSMetaClass meta;
    OSMetaClass *as_meta() { return &meta; }
    bool init(const char *, const OSMetaClass *, uint32_t, OSObject *(*)(const OSMetaClass *)) { std::abort(); }
};
inline uint64_t *clone_vtable(const uint64_t *, uint32_t) { std::abort(); }
template<class Method> void set_vslot(uint64_t *, uint32_t, Method) {}
inline void install_vptr(void *, const uint64_t *) {}

namespace kpi {
inline constexpr uint32_t kVtableSlotsIORS232SerialStreamSync = 1, kSlotGetMetaClass = 0, kSlotFree = 0,
    kSlotSerAttach = 0, kSlotSerAcquirePort = 0, kSlotSerReleasePort = 0, kSlotSerSetState = 0,
    kSlotSerGetState = 0, kSlotSerWatchState = 0, kSlotSerNextEvent = 0, kSlotSerExecuteEvent = 0,
    kSlotSerRequestEvent = 0, kSlotSerEnqueueEvent = 0, kSlotSerDequeueEvent = 0, kSlotSerEnqueueData = 0,
    kSlotSerDequeueData = 0;
}
}  // namespace pectin
