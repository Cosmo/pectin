#pragma once
/* The power manager counts down from 15 seconds and resets the chip at zero. A system timer interrupt
 * refills the countdown, not a thread, so a busy kernel can't miss it. */

#include <stdint.h>

namespace pectin::watchdog {

/* Power manager. It ignores writes without the password. */
inline constexpr uint64_t kPowerPhys = 0x107d200000ULL;
inline constexpr uint32_t kPassword = 0x5a000000u;
inline constexpr uint32_t kControl = 0x1cu;
inline constexpr uint32_t kCountdown = 0x24u;         /* 20 bits, 65536 ticks per second */
inline constexpr uint32_t kActionMask = 0x30u;
inline constexpr uint32_t kFullReset = 0x20u;
inline constexpr uint32_t kLimit = 15u << 16;

/* System timer at 1 MHz. Channel 3 is free. XNU's PL031 driver writes to channels 0 and 1. */
inline constexpr uint64_t kTimerPhys = 0x107c003000ULL;
inline constexpr uint32_t kStatus = 0x00u;            /* write 1 to clear a match */
inline constexpr uint32_t kCounter = 0x04u;
inline constexpr uint32_t kCompare = 0x18u;
inline constexpr uint32_t kMatch = 1u << 3;
inline constexpr uint32_t kIntId = 99u;               /* GIC SPI 67 */
inline constexpr uint32_t kPeriodUs = 5000000u;

/* Lies in the last 16 bytes of /pram while the watchdog runs. If it is still there after a restart, the
 * watchdog caused it: stage 1 looks for it (keep_panic_log() in kernel/image.py). */
inline constexpr char kMarker[] = "PectinWatchdogOn";
inline constexpr uint32_t kMarkerBytes = sizeof kMarker - 1;
static_assert(kMarkerBytes == 16);

template<class Registers>
class Watchdog {
    Registers power_{}, timer_{};
    void *marker_ = nullptr;
    uint32_t ticks_ = 0, writers_ = 0;
    bool armed_ = false, stopped_ = false;

    /* Either stop() sees this writer and waits, or the writer sees that it was stopped. */
    void refill(bool arm) noexcept {
        __atomic_fetch_add(&writers_, 1u, __ATOMIC_SEQ_CST);
        if (!__atomic_load_n(&stopped_, __ATOMIC_SEQ_CST)) {
            power_.wr32(kCountdown, kPassword | kLimit);
            if (arm) {
                const uint32_t control = power_.rd32(kControl) & 0x00ffffffu & ~kActionMask;
                power_.wr32(kControl, kPassword | control | kFullReset);
                __atomic_store_n(&armed_, true, __ATOMIC_RELEASE);
            }
        }
        __atomic_fetch_sub(&writers_, 1u, __ATOMIC_SEQ_CST);
    }

    void set_marker(bool on) noexcept {
        if (!marker_) return;
        constexpr char none[kMarkerBytes]{};
        __builtin_memcpy(marker_, on ? kMarker : none, kMarkerBytes);
        __asm__ volatile("dsb sy" ::: "memory");
    }

public:
    Registers &power() noexcept { return power_; }
    Registers &timer() noexcept { return timer_; }
    uint32_t ticks() const noexcept { return __atomic_load_n(&ticks_, __ATOMIC_ACQUIRE); }
    bool armed() const noexcept { return __atomic_load_n(&armed_, __ATOMIC_ACQUIRE); }

    void schedule(uint32_t us) noexcept {
        timer_.wr32(kStatus, kMatch);
        timer_.wr32(kCompare, timer_.rd32(kCounter) + us);
        (void)timer_.rd32(kStatus);     /* the line is low before the handler returns */
    }

    /* Whether the firmware has started the countdown. */
    bool running() noexcept { return power_.rd32(kControl) & kFullReset; }

    /* In the interrupt. Without a refill, the Pi restarts when the countdown ends. */
    void tick(bool wanted) noexcept {
        schedule(kPeriodUs);
        if (armed() && wanted) refill(false);
        __atomic_fetch_add(&ticks_, 1u, __ATOMIC_RELEASE);
    }

    void arm() noexcept { refill(true); }

    /* From now on, a reset by the watchdog leaves the marker. Every other way to end macOS removes it. */
    void mark(void *place) noexcept {
        marker_ = place;
        set_marker(true);
    }

    /* Before the firmware restarts the board or turns it off with the same countdown: a refill would
     * put that off. Doesn't wait forever for a core that failed during a refill. */
    void stop() noexcept {
        set_marker(false);
        __atomic_store_n(&stopped_, true, __ATOMIC_SEQ_CST);
        const uint32_t begin = timer_.rd32(kCounter);
        while (__atomic_load_n(&writers_, __ATOMIC_SEQ_CST) && timer_.rd32(kCounter) - begin < 1000u) {}
    }

    /* The machine sleeps. Nothing could refill the countdown, so it stops. One core is left, and its
     * interrupts are off, so no refill is running. */
    void pause() noexcept {
        if (!armed()) return;
        power_.wr32(kControl, kPassword | (power_.rd32(kControl) & 0x00ffffffu & ~kActionMask));
        set_marker(false);
    }

    /* The same core after waking. The timer has lost its settings. */
    void resume() noexcept {
        if (!armed()) return;
        schedule(kPeriodUs);
        refill(true);
        set_marker(true);
    }

    /* A panic begins: it gets the full 15 seconds to write its log, but only once. */
    void last_refill() noexcept {
        set_marker(false);              /* before XNU computes the log's checksum */
        if (armed()) refill(false);
        stop();
    }
};

/* Refills a countdown that the firmware has started because of config.txt. Unless open_timeout is 0,
 * the refills end after that many seconds if watchdogd hasn't checked in. */
void take_over(uint32_t open_timeout) noexcept;

/* Starts the watchdog if the firmware hasn't, and the service for watchdogd. */
void start() noexcept;

/* System sleep, with one core left and its interrupts off. */
void system_sleep() noexcept;
void system_wake() noexcept;

}  // namespace pectin::watchdog
