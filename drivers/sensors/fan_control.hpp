#pragma once
#include "fan_rp1.hpp"
#include "cooling.hpp"
#include "clock_policy.hpp"

namespace pectin::fan {

// Raspberry Pi pwm-fan levels are 0..255, not percentages. The RP1 clock
// period is 20 ns. Round up in ns, then to the nearest hardware tick.
constexpr uint32_t pwm_ticks(uint32_t period_ns, uint32_t level) noexcept {
    const auto ns = (level * (period_ns - 1u) + 254u) / 255u;
    return (ns + 10u) / 20u;
}

struct Trips {
    bool raised[4]{};
    uint32_t update(const Config &c, uint32_t temp) noexcept {
        uint32_t level = 0;
        for (unsigned i=0; i<4; ++i) {
            const auto &s = c.steps[i];
            raised[i] = temp >= (raised[i] ? s.enter - s.hysteresis : s.enter);
            if (raised[i]) level = s.level;
        }
        return level;
    }
};

enum class Condition { Unobserved, Stopped, Starting, Running, MissingFeedback, Emergency };

struct Point { uint32_t duty, rpm; };

// Mac apps offer fan control only between a lowest and a highest speed. Neither the connector nor the device tree
// says what they are, and fans differ, so both are measured at every start.
struct Range {
    Point low{}, high{};
    bool ready() const noexcept { return low.duty && low.duty < high.duty && low.rpm < high.rpm; }
};

// Full speed first, because the firmware has just started the fan, then the slowest step of the curve. A fan that
// reports no speed while it runs at full speed has no speed signal.
struct Measurement {
    static constexpr uint32_t kSettled = 50; // two readings within 2%
    static constexpr uint32_t kSamples = 8;  // per speed, one second apart
    enum class Phase { Full, Slow, Done } phase{};
    uint32_t samples{}, previous{};

    static uint32_t slowest(const Config &c) noexcept {
        for (const auto &s : c.steps) if (s.level) return s.level;
        return 0;
    }
    uint32_t duty(const Config &c) const noexcept { return phase == Phase::Full ? 255u : slowest(c); }
    void restart() noexcept { samples = previous = 0; }

    // Takes the reading of the duty that has been applied since the last call.
    void sample(const Config &c, uint32_t rpm, Range &range) noexcept {
        const auto diff = rpm > previous ? rpm - previous : previous - rpm;
        const bool settled = samples >= 2 && previous && diff <= previous / kSettled;
        previous = rpm;
        if (++samples < kSamples && !settled) return;
        (phase == Phase::Full ? range.high : range.low) = Point{duty(c),rpm};
        phase = phase == Phase::Full && rpm && slowest(c) ? Phase::Slow : Phase::Done;
        restart();
    }
};

// The least cooling an app can ask for: nothing below 76 °C, then a steady rise to full speed at 82 °C. It starts at a
// level that is known to turn the fan and stays on until 71 °C.
struct HeatGuard {
    bool on{};
    uint32_t update(uint32_t temp, uint32_t slowest) noexcept {
        on = temp >= (on ? 71000u : 76000u);
        if (!on) return 0;
        if (temp >= 82000u) return 255;
        return temp <= 76000u ? slowest : slowest + (temp - 76000u) * (255u - slowest) / 6000u;
    }
};

struct Controller {
    Telemetry state{};
    Trips policy{};
    HeatGuard guard{};
    Range range{};
    Measurement measurement{};
    Condition condition{};
    Point lower{}, upper{};
    uint32_t floor{}, boost{}, missed{}, zero_ticks{}, stable{};
    bool hot{}, chosen{}; // chosen: an app has set a speed, which can be zero
    bool high_power{};    // every step of the curve starts 10 °C sooner

    void automatic() noexcept {
        state.manual = chosen = false;
        state.requested_rpm = boost = 0;
    }

    bool measuring() const noexcept { return measurement.phase != Measurement::Phase::Done; }

    // A duty between two measured points. The caller narrows them down, so the fan's curve needn't be a line.
    static uint32_t between(Point a, Point b, uint32_t rpm) noexcept {
        if (b.duty <= a.duty + 1 || b.rpm <= a.rpm || rpm <= a.rpm) return a.duty + 1;
        const auto duty = a.duty + (b.duty - a.duty) * (rpm - a.rpm) / (b.rpm - a.rpm);
        return duty <= a.duty ? a.duty + 1 : duty >= b.duty ? b.duty - 1 : duty;
    }

    // As on a Mac, a request outlives the connection it came on. Stats opens a new one for every request.
    Result request(bool mode, uint32_t value, bool privileged) noexcept {
        if (!privileged) return Result::Denied;
        if (mode && !value) {
            automatic();
            return Result::Success;
        }
        // Stats clears the speed after it returns the fan to automatic control.
        if (!mode && !value && !state.manual) return Result::Success;
        if (!state.controllable) return Result::Unavailable;
        if (mode) {
            if (value != 1) return Result::Invalid;
            state.manual = true;
        } else {
            if (!state.manual) return Result::Denied;
            if (value == UINT32_MAX) return Result::Invalid;
            if (value && value < range.low.rpm) value = range.low.rpm;
            if (value > range.high.rpm) value = range.high.rpm;
            if (chosen && state.requested_rpm == value) return Result::Success;
            chosen = true;
            state.requested_rpm = value;
            lower = range.low;
            upper = range.high;
            if (!value) boost = 0;
            else if (value == upper.rpm) boost = upper.duty;
            else if (value == lower.rpm) boost = lower.duty;
            else boost = between(lower,upper,value);
        }
        return Result::Success;
    }

    void emergency(Condition reason) noexcept {
        automatic();
        state.controllable = false;
        condition = reason;
        state.duty = 255;
        stable = 0;
        measurement.restart();
    }

    // rpm is the RP1 observation for the PREVIOUS duty. A zero at rest is
    // normal. With no established tach feedback, zero cannot prove a stall.
    void sample(const Config &c, uint32_t temp, uint32_t rpm) noexcept {
        const auto old = state.duty;
        state.temp_millic = temp && temp < 125000u ? temp : 0;
        state.tach_rpm = c.tach && rpm != UINT32_MAX ? rpm : 0;
        if (state.tach_rpm) state.measured = true;
        if (!state.temp_millic) {
            if (!missed++ && old) return;
            return emergency(Condition::Emergency);
        }
        missed = 0;
        hot = mbox::clock_policy::Policy::throttled(hot,temp);
        if (!c.valid || hot || temp >= c.critical) return emergency(Condition::Emergency);
        const auto least = guard.update(temp,Measurement::slowest(c));
        floor = policy.update(c,high_power ? temp + 10000u : temp);
        if (chosen) floor = least;
        if (!old || state.tach_rpm) zero_ticks = 0;
        else if (state.measured && ++zero_ticks >= 3) {
            if (measurement.phase == Measurement::Phase::Slow) measurement.phase = Measurement::Phase::Done;
            return emergency(Condition::MissingFeedback);
        }

        if (!state.measured) condition = Condition::Unobserved;
        else if (state.tach_rpm) condition = Condition::Running;
        else condition = old ? Condition::Starting : Condition::Stopped;

        if (!c.tach) measurement.phase = Measurement::Phase::Done;
        if (measuring()) {
            if (old == measurement.duty(c)) measurement.sample(c,state.tach_rpm,range);
            if (measuring()) {
                // A hot board gets its cooling first. The slowest speed is measured once it has cooled down.
                const auto wanted = measurement.duty(c);
                state.duty = wanted > least ? wanted : least;
                return;
            }
        }
        state.controllable = range.ready();
        if (range.ready()) {
            state.min_rpm = range.low.rpm;
            state.max_rpm = range.high.rpm;
        }
        if (state.requested_rpm && old == boost && stable >= 2 && state.tach_rpm) {
            // Narrow down the duty between the measured points. After
            // convergence trim one unit if the load changes.
            const auto target = state.requested_rpm;
            const auto band = target / 50;
            if (rpm < target - band && old < range.high.duty) {
                lower = {old,rpm};
                boost = between(lower,upper,target);
            } else if (rpm > target + band && old > range.low.duty) {
                upper = {old,rpm};
                boost = lower.duty + 1 < old ? between(lower,upper,target) : old - 1;
            }
        }
        state.duty = boost > floor ? boost : floor;
        if (old != state.duty) stable = 0;
        else if (stable < 3) ++stable;
    }
};

// Exponential moving average (alpha = 0.25, ~3-4 s time constant at 1 Hz) to
// smooth raw AVS TMON sensor jitter so brief bursts don't trigger fan hunting.
// High/critical or invalid readings bypass filtering immediately for safety.
struct TempFilter {
    uint32_t filtered{};
    uint32_t update(uint32_t raw, uint32_t critical = 85000u) noexcept {
        if (!raw || raw >= 125000u) return raw;
        const uint32_t bypass = critical < 75000u ? critical : 75000u;
        if (!filtered || raw >= bypass) {
            filtered = raw;
            return raw;
        }
        filtered = (filtered * 3u + raw + 2u) / 4u;
        return filtered;
    }
};

// Acoustic slew-rate limiter for automatic PWM transitions: glides smoothly
// between steps (+10/s up, -8/s down) instead of snapping instantaneously.
// Jumps straight to minimum spin-up duty from 0, cuts cleanly below 40 on
// spindown, and snaps immediately on boot, manual control, or emergency.
struct SlewLimiter {
    static constexpr uint32_t kStepUp = 10u;
    static constexpr uint32_t kStepDown = 8u;
    static constexpr uint32_t kMinSpin = 75u;
    static constexpr uint32_t kCutoff = 40u;
    uint32_t current{};

    uint32_t step(uint32_t target, bool snap = false) noexcept {
        if (snap || target >= 255u || target == current) {
            current = target;
            return current;
        }
        if (target > current) {
            if (current == 0u) {
                current = target < kMinSpin ? target : kMinSpin;
            } else {
                const uint32_t delta = target - current;
                current += delta < kStepUp ? delta : kStepUp;
            }
        } else {
            const uint32_t delta = current - target;
            current -= delta < kStepDown ? delta : kStepDown;
            if (target == 0u && current < kCutoff) current = 0u;
        }
        return current;
    }
};

} // namespace pectin::fan
