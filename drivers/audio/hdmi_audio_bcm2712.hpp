#pragma once

#include "hdmi_sink.hpp"

#include <stddef.h>
#include <stdint.h>

namespace pectin::hdmi_audio {

using hdmi_packets::LpcmRates;

struct StreamFormat {
    uint32_t hz;
    uint8_t channels, bits;

    constexpr bool operator==(const StreamFormat &) const = default;
};

bool enabled() noexcept;
// From the display driver, before it reports a monitor.
void use_display(uint32_t hvs_version) noexcept;
// The display driver reports both ports. The link is down for a new video mode. The monitor stays.
void invalidate_link(uint32_t port) noexcept;
void remove_sink(uint32_t port) noexcept;
void reconnect_sink(uint32_t port, const uint8_t *edid, size_t length, const char *monitor) noexcept;
void register_device() noexcept;

// One HDMI port. Both play independently.
struct Port;
inline constexpr uint32_t kPortCount = 2;
Port &hdmi_port(uint32_t number) noexcept;

const char *controller_compatible(const Port &p) noexcept;
const char *sink_name(const Port &p) noexcept;
// The 16 bytes of the EDID from the manufacturer to the size.
const uint8_t *sink_identity(const Port &p) noexcept;
// The connected monitor that takes sound, or 0. Each connection has its own number.
uint32_t connected_sink(const Port &p) noexcept;
// What the monitor lists and the video mode leaves room for. Fails without an active link.
bool offered_rates(const Port &p, LpcmRates &out) noexcept;
// Called after a monitor or video mode is ready, and after a monitor has gone.
void set_sink_callback(void (*cb)(void *) noexcept, void *ctx) noexcept;

// No stream may run on this port.
bool prepare(Port &p) noexcept;
void set_wrap_callback(Port &p, void (*cb)(void *, uint64_t) noexcept, void *ctx) noexcept;
bool irq_active(const Port &p) noexcept;
bool start(Port &p, const StreamFormat &format) noexcept;
// stop requires a settled packet. The engine asks only whether transport stopped.
bool stop(Port &p) noexcept;
bool stop_transport(Port &p) noexcept;
// Whether a monitor that takes sound is ready.
bool link_ok(const Port &p) noexcept;
bool link_clock_unchanged(const Port &p) noexcept;
bool dma_frame(const Port &p, uint32_t &frame) noexcept;
void log_transport_state(const Port &p, bool hdmi_active) noexcept;
// Takes 24-bit samples in the channel order of macOS, for the channels of the last start.
void write_frame(const Port &p, uint32_t frame, const int32_t *samples) noexcept;
void write_barrier() noexcept;

} // namespace pectin::hdmi_audio
