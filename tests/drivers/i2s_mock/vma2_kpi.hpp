// SPDX-License-Identifier: MIT
#pragma once
#include "../hdmi_audio_engine_mock/vma2_kpi.hpp"

// The registers and memory that the I2S drivers use lead to the model of RP1 in i2s_test.cpp.
namespace pectin {
struct IOMemoryDescriptor; struct IORegistryEntry; struct task;
using IOOptionBits = uint32_t; using IOByteCount = uint64_t;
using IOInterruptHandlerFn = void (*)(OSObject *, void *, IOService *, int);
struct IOSimpleLock { bool held; };

uint32_t model_read(uint64_t address);
void model_write(uint64_t address, uint32_t value);
class MmioRegion {
    uint64_t base_ = 0;
    size_t size_ = 0;
public:
    bool map(uint64_t address, size_t bytes) noexcept { base_ = address; size_ = bytes; return true; }
    uint32_t rd32(uint32_t offset) const noexcept { assert(offset + 4 <= size_); return model_read(base_ + offset); }
    void wr32(uint32_t offset, uint32_t value) const noexcept { assert(offset + 4 <= size_); model_write(base_ + offset, value); }
};

uint64_t now_usec() noexcept;
inline void cpu_cache_clean_inv(void *, size_t) noexcept {}

extern "C" {
inline task *kpi_kernel_task;
uint64_t kpi_mach_absolute_time();
void kpi_IODelay(unsigned us);
void kpi_IOSleep(unsigned ms);
bool kpi_ml_set_interrupts_enabled(bool on);
inline IOSimpleLock *kpi_IOSimpleLockAlloc() { static IOSimpleLock lock; return &lock; }
inline void kpi_IOSimpleLockLock(IOSimpleLock *lock) { assert(!lock->held); lock->held = true; }
inline void kpi_IOSimpleLockUnlock(IOSimpleLock *lock) { assert(lock->held); lock->held = false; }
inline IORegistryEntry *kpi_IOBSDRegistryEntryForDeviceTree(const char *path) {
    assert(!std::strcmp(path, "/arm-io/rp1-msi"));
    return reinterpret_cast<IORegistryEntry *>(mock_vtable);
}
inline void *kpi_OSMetaClassBase_metaCast(void *object, const char *) { return object; }
IOReturn kpi_IOService_registerInterrupt(IOService *, int vector, OSObject *, IOInterruptHandlerFn, void *);
inline IOReturn kpi_IOService_enableInterrupt(IOService *, int) { return kIOReturnSuccess; }
inline IOReturn kpi_IOService_disableInterrupt(IOService *, int) { return kIOReturnSuccess; }
inline IOReturn kpi_IOService_unregisterInterrupt(IOService *, int) { return kIOReturnSuccess; }
inline IOBufferMemoryDescriptor *kpi_IOBufferMemoryDescriptor_inTaskWithPhysicalMask(task *, uint32_t, uint64_t, uint64_t) { return nullptr; }
inline IOReturn kpi_IOGeneralMemoryDescriptor_prepare(IOMemoryDescriptor *, uint32_t) { return kIOReturnSuccess; }
inline void kpi_IOGeneralMemoryDescriptor_complete(IOMemoryDescriptor *, uint32_t) {}
uint64_t kpi_IOGeneralMemoryDescriptor_getPhysicalSegment(IOMemoryDescriptor *, uint64_t, uint64_t *length, uint32_t);
}
}
