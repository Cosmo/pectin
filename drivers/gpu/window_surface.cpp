#include "window_surface.hpp"
#include "v3d71_hw.hpp"

namespace pectin::window_surface {

namespace {

/* IOKit's IOAccelSurfaceControl.h */
enum Method : uint32_t { kSetIdMode = 7u, kSetShape = 9u, kControl = 16u };
inline constexpr uint32_t kControlCopyPort = 0x14u;
inline constexpr uint32_t kShapeStaleBacking = 4u;
inline constexpr uint32_t kUnknownModes = 0xff8033c0u;
struct Region {            /* IOAccelDeviceRegion */
    uint32_t rectangles;
    int16_t x, y, width, height;
};

IOLock *g_lock = nullptr;
Surface *g_surfaces = nullptr;

struct Guard {
    Guard() noexcept { kpi_IOLockLock(g_lock); }
    ~Guard() noexcept { kpi_IOLockUnlock(g_lock); }
};

void drop_buffers(Surface &surface) noexcept {
    for (auto &buffer : surface.buffers) {
        if (buffer) kpi_OSObject_release(reinterpret_cast<const OSObject *>(buffer));
        buffer = nullptr;
    }
}

Size drawn_size(const Surface &surface) noexcept {
    return surface.backing == Size{} ? surface.window : surface.backing;
}

/* A new size or format needs new buffers, which the renderer makes when it attaches again. */
template<class Change>
void change(Surface &surface, Change apply) noexcept {
    const Size size = drawn_size(surface);
    const uint32_t depth = surface.mode & 0xfu;
    apply();
    if (!(size == drawn_size(surface)) || depth != (surface.mode & 0xfu)) drop_buffers(surface);
}

IOReturn copy_port(const Surface &surface, uint64_t index, uint64_t &out) noexcept {
    out = 0u;
    if (index >= 2u || !surface.buffers[index]) return kIOReturnNotFound;
    uint32_t name = 0u;
    const IOReturn result = kpi_IOSurfaceRoot_copyPortNameForSurfaceInTask(v3d::surface_root(), surface.task,
                                                                          surface.buffers[index], &name);
    out = name;
    return result;
}

}  // namespace

void open(Surface &surface, task_t task) noexcept {
    Guard guard;
    surface.task = task;
    surface.open = true;
    surface.next = g_surfaces;
    g_surfaces = &surface;
}

void close(Surface &surface) noexcept {
    Guard guard;
    for (auto **link = &g_surfaces; *link; link = &(*link)->next) {
        if (*link != &surface) continue;
        *link = surface.next;
        break;
    }
    drop_buffers(surface);
    surface.open = false;
}

IOReturn call(Surface &surface, uint32_t selector, IOExternalMethodArguments &args) noexcept {
    const auto *in = args.scalarInput;
    if (!in || args.scalarInputCount < 2u) return kIOReturnBadArgument;
    Guard guard;
    if (!surface.open) return kIOReturnNotOpen;
    switch (selector) {
        case kSetIdMode:
            if (!in[0] || (in[1] & kUnknownModes)) return kIOReturnBadArgument;
            change(surface, [&] {
                surface.id = static_cast<uint32_t>(in[0]);
                surface.mode = static_cast<uint32_t>(in[1]);
            });
            return kIOReturnSuccess;
        case kSetShape: {
            const auto *region = static_cast<const Region *>(args.structureInput);
            if (!region || args.structureInputSize < sizeof(*region) || in[1] || region->width < 0 ||
                region->height < 0) return kIOReturnBadArgument;
            /* macOS gives a window without a size one pixel. */
            const bool empty = !region->width || !region->height;
            const Size size = empty ? Size{1u, 1u} : Size{static_cast<uint16_t>(region->width),
                                                          static_cast<uint16_t>(region->height)};
            change(surface, [&] {
                surface.window = size;
                if (in[0] & kShapeStaleBacking) surface.backing = {};
            });
            return kIOReturnSuccess;
        }
        case kControl:
            if (in[0] != kControlCopyPort || !args.scalarOutput || !args.scalarOutputCount)
                return kIOReturnBadArgument;
            args.scalarOutputCount = 1u;
            return copy_port(surface, in[1], args.scalarOutput[0]);
        default:
            return kIOReturnUnsupported;
    }
}

IOReturn share(task_t task, IOExternalMethodArguments &args) noexcept {
    const auto *in = args.scalarInput;
    auto *out = args.scalarOutput;
    if (!in || args.scalarInputCount < 4u || !in[0] || !out || args.scalarOutputCount < PECTIN_WINDOW_SURFACE_WORDS)
        return kIOReturnBadArgument;
    Guard guard;
    auto *surface = g_surfaces;
    while (surface && (surface->task != task || surface->id != in[0])) surface = surface->next;
    if (!surface) return kIOReturnNotFound;
    if (const auto packed = static_cast<uint32_t>(in[3]))
        change(*surface, [&] {
            surface->backing = {static_cast<uint16_t>(packed), static_cast<uint16_t>(packed >> 16)};
        });
    const Size size = drawn_size(*surface);
    /* Contexts can share a window. The first one's buffer stays. */
    if (in[2] && in[1] < 2u && !surface->buffers[in[1]]) {
        auto *root = v3d::surface_root();
        auto *made = root ? kpi_IOSurfaceRoot_lookupSurface(root, static_cast<uint32_t>(in[2]), task) : nullptr;
        if (made && kpi_IOSurface_getWidth(made) == size.width && kpi_IOSurface_getHeight(made) == size.height)
            surface->buffers[in[1]] = made;
        else if (made)
            kpi_OSObject_release(reinterpret_cast<const OSObject *>(made));
    }
    out[0] = surface->mode;
    out[1] = size.width | static_cast<uint32_t>(size.height) << 16;
    (void)copy_port(*surface, in[1], out[2]);
    args.scalarOutputCount = PECTIN_WINDOW_SURFACE_WORDS;
    return kIOReturnSuccess;
}

bool init() noexcept { return (g_lock = kpi_IOLockAlloc()) != nullptr; }

}  // namespace pectin::window_surface
