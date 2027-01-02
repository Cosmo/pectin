#pragma once
#include <stdint.h>

namespace pectin::fan {

struct Telemetry {
    uint32_t temp_millic, duty, tach_rpm, requested_rpm;
    uint32_t min_rpm, max_rpm; // measured at startup, zero until then
    bool active, automatic, controllable, manual;
    bool measured; // the fan has reported its speed
};

enum class Result { Success, Invalid, Unavailable, Denied };

bool init() noexcept;
void query_telemetry(Telemetry &out) noexcept;
Result request(bool mode, uint32_t value) noexcept;
void set_high_power(bool on) noexcept;

} // namespace pectin::fan
