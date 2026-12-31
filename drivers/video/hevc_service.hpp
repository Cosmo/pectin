#pragma once
#include <stdint.h>
#include "vma2_kpi.hpp"
#include "isp_tiles.hpp"
namespace pectin::hevc::isp { struct Look; }
// Selectors 32 to 36 and 38 of IOAccelV3DUserClient. The contract is hevc_uapi.h.
namespace pectin::hevc::service {
bool init() noexcept;       // once, before any client exists. Touches no hardware
void system_sleep() noexcept;   // waits for the running jobs and starts no other
void system_wake() noexcept;    // the same thread, with the mailbox back
pectin::IOReturn call(uintptr_t owner,pectin::task_t task,uint32_t selector,pectin::IOExternalMethodArguments &) noexcept;
// Client closed, crashed or destroyed. Returns when the hardware can no longer
// reach any of its buffers, or has given those buffers up until reboot.
// Must run before the client's buffer objects are released.
void close_owner(uintptr_t owner) noexcept;

// A camera sensor's way to the camera processor, which takes turns with the videos.
// Its buffers stay mapped until reboot. Both calls may sleep.
struct Camera;
inline constexpr uint32_t camera_raws=3, camera_videos=4;
struct CameraBuffers { pectin::IOBufferMemoryDescriptor *raw[camera_raws], *video[camera_videos]; };
// Null if the hardware isn't ready, for example too warm. That can change.
Camera *open_camera(const isp::Raw &,const CameraBuffers &) noexcept;
// Turns one raw picture into 2vuy video. One call at a time for each camera.
bool develop(Camera &,uint32_t raw,uint32_t video,const isp::Look &,uint32_t &us) noexcept;
}
