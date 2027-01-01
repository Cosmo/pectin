#pragma once

#include "vma2_kpi.hpp"

namespace pectin::platform {

inline void dsb_sy() noexcept { asm volatile("dsb sy" ::: "memory"); }
inline void dsb_ld() noexcept { asm volatile("dsb ld" ::: "memory"); }
inline void dsb_st() noexcept { asm volatile("dsb st" ::: "memory"); }

class ScopedIoLock final {
    IOLock *const held;
public:
    explicit ScopedIoLock(IOLock *value) noexcept : held(value) {
        if (held) kpi_IOLockLock(held);
    }
    ScopedIoLock(const ScopedIoLock &) = delete;
    ScopedIoLock &operator=(const ScopedIoLock &) = delete;
    ~ScopedIoLock() {
        if (held) kpi_IOLockUnlock(held);
    }
};

} // namespace pectin::platform
