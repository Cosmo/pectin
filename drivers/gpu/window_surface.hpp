#pragma once
#include <stdint.h>

#include "vma2_kpi.hpp"

/* The accelerator surface behind an OpenGL window, macOS's IOAccelSurface2 client. SkyLight opens one in the
 * application's process, tells it the size of the window and asks it for the picture to show. OpenGL's renderer
 * finds it by its number and draws into the same buffers. */
namespace pectin::window_surface {

inline constexpr uint32_t kClientType = 0x20u;   /* kIOAccelSurface2ClientType */

struct Size {
    uint16_t width, height;
    bool operator==(const Size &) const = default;
};

struct Surface {
    Surface *next;
    task_t task;
    IOSurface *buffers[2];   /* front and back, made by the renderer */
    uint32_t id, mode;       /* mode: kIOAccelSurfaceMode... */
    Size window, backing;    /* backing: the size to draw at, empty when it follows the window */
    bool open;
};

bool init() noexcept;
void open(Surface &surface, task_t task) noexcept;
void close(Surface &surface) noexcept;
/* a request from SkyLight */
IOReturn call(Surface &surface, uint32_t selector, IOExternalMethodArguments &args) noexcept;
/* PECTIN_WINDOW_SURFACE, from PectinMetal in the same task */
IOReturn share(task_t task, IOExternalMethodArguments &args) noexcept;

}  // namespace pectin::window_surface
