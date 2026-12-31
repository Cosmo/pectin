#pragma once
/* RP1 CSI-2 camera ports on Raspberry Pi 5.
 * pectin_cam selects the startup behavior:
 *   0  Leave both camera ports untouched.
 *   1  Probe both ports and offer detected cameras to macOS (default).
 *   2  Probe and run a capture self-test without offering cameras.
 *   3  Run the capture self-test before offering cameras.
 */

#include <stddef.h>
#include <stdint.h>

#include "cam_rp1_regs.hpp"
#include "vma2_kpi.hpp"

namespace pectin::cam {

struct CamPortStatus {
    bool probed;
    bool present;
    bool streaming;
    bool mono;
    bool vcm_present;
    bool video_ready;      /* the sensor has a 1280x720@30 mode for macOS */
    uint16_t video_lines;  /* frame length of that mode, the limit for the exposure */
    SensorId sensor_id;
    uint16_t raw_chip_id;
    uint32_t dphy_version;
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint32_t frame_bytes;
    uint64_t frames_captured;
    uint64_t latest_frame_seq;
};

/* Launch non-blocking camera bring-up (respects `pectin_cam` boot-arg). */
bool init() noexcept;

/* Query probed state for port 0 (CAM0) or port 1 (CAM1). */
bool is_sensor_present(uint32_t port) noexcept;
bool get_port_info(uint32_t port, CamPortStatus &out) noexcept;

/* Start / stop raw CSI-2 ch0 DMA capture on a probed port.
 * For IMX219: mode_idx 0 = 1640x1232@30, mode_idx 1 = 1280x720@30. OV5647 always uses 1280x720@30. */
bool start_capture(uint32_t port, uint32_t mode_idx = 0u, bool test_pattern = false) noexcept;
bool stop_capture(uint32_t port) noexcept;

/* A picture as the sensor sent it, 16 bits for each pixel, in one of the buffers of the port. */
struct RawPicture {
    uint32_t buffer;
    const uint8_t *bytes;
    uint32_t stride, width, height;
    uint64_t number;
};

/* Waits for a picture other than the one with the number `seen`. It stays untouched until the
 * next call for the same port. */
bool wait_picture(uint32_t port, uint64_t seen, uint64_t deadline_us, RawPicture &out) noexcept;

/* The buffers of a port. They exist from the first start_capture on and are never released. */
bool capture_memory(uint32_t port, IOBufferMemoryDescriptor *(&out)[CamFrameRing::kBuffers]) noexcept;

/* Sensor exposure (coarse lines) and analog gain (8.8 fixed point, 256 = 1.0x). */
bool set_exposure_lines(uint32_t port, uint32_t lines) noexcept;
bool set_analog_gain_x256(uint32_t port, uint32_t gain_x256) noexcept;

/* System sleep: stop both ports and switch their sensors off. On wake, a port that was
 * capturing starts again. Nothing touches RP1 in between, or after it failed to come back. */
void system_sleep() noexcept;
void system_wake(bool rp1_back) noexcept;

/* Dump RP1 D-PHY / MIPICFG / CSI2 status, discard counters, and CH0 debug to UART + IOLog. */
void dump_diagnostics(uint32_t port) noexcept;

}  // namespace pectin::cam
