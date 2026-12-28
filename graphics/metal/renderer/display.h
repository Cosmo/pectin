#pragma once
#include "context.h"

static inline bool pectin_swap_route(const uint64_t *route, uint32_t count) {
    return (count == 1 && route[0] == 2) ||
           (count == 2 && route[0] == 1 && route[1] == PECTIN_SWAP_NATIVE_RASTER);
}

// QuartzCore's swap chain can have a different format and size from
// full-screen intermediate surfaces in the very same command buffer.
enum { PectinFramebuffer = 1, PectinIntermediate, PectinUnnamed, PectinOtherSurface };
static inline int pectin_surface_name(const char *n) {
    static const char *const kIntermediates[] = {
        "CA Snapshot", "CA Flipbook Frame", "CA Flipbook Intermediate Clone Frame", "CA Assembly Buffer", "CA Clone Surface",
        "CA Cloning Terminator Surface", "CA Backdrops", "CA Estimate Surface", "CA PSE Surface",
        "CA Virtual Surface", "CA Virtual IOSurface", "CA Image Slot", "CA Layer", "CA Test Framebuffer",
    };
    if (strcmp(n, "CA Framebuffer") == 0 || strcmp(n, "CA Transient Framebuffer") == 0) return PectinFramebuffer;
    for (size_t i = 0; i < sizeof(kIntermediates) / sizeof(kIntermediates[0]); ++i)
        if (strcmp(n, kIntermediates[i]) == 0) return PectinIntermediate;
    /* SkyLight names screen-capture targets with the SL.<decimal>:CaptureSurface format.
     * Their BGRA8 size rank can exceed that of the actual CA framebuffer. */
    if (n[0] == 'S' && n[1] == 'L' && n[2] == '.') {
        const char *suffix = n + 3;
        while (*suffix >= '0' && *suffix <= '9') ++suffix;
        if (suffix != n + 3 && strcmp(suffix, ":CaptureSurface") == 0) return PectinIntermediate;
    }
    return PectinOtherSurface;
}

// Negative means the owner is unknown and the size still decides (ranks 1 to 4).
static inline int pectin_surface_rank(int kind, bool seenFramebuffer) {
    if (kind == PectinFramebuffer) return 5;
    if (kind == PectinIntermediate || (kind == PectinUnnamed && seenFramebuffer)) return 0;
    return -1;
}

typedef struct {
    uint64_t generation;
    uint32_t width, height, pitch, size;
    uint32_t white;  // nits of the desktop's white in HDR10, 0 in SDR
} PectinDisplayMode;

typedef struct {
    unsigned index;  // 0 or 1
    PectinDisplayMode mode;
    uint8_t *cpu[2];
    uint32_t handle, gpuVa;
    int flipState;  // 0 before negotiation, 1 while flipping, -1 for a single buffer
    double nextCheck;
} PectinDisplay;

// A missed deadline leaves the old front and the queued buffer owned by
// the display. Only a driver that has stopped flipping can offer plane zero.
enum { PectinScanoutRetry = -2, PectinScanoutSingle = -1 };
static inline int pectin_scanout_result(PectinDisplay *display, kern_return_t status,
                                        const uint64_t *out, uint32_t count) {
    if (status == KERN_SUCCESS && count >= 4 && out[0] <= 1 && out[1] && out[1] <= UINT32_MAX &&
        out[2] >= (uint64_t)display->mode.pitch * display->mode.height && out[3] == 1 - out[0])
        return (int)out[0];
    if (status == (kern_return_t)0xe00002c7) { // kIOReturnUnsupported
        display->flipState = -1;
        return PectinScanoutSingle;
    }
    return PectinScanoutRetry;
}

static inline bool pectin_display_mode(mach_port_t connection, unsigned index, PectinDisplayMode *mode) {
    const uint64_t which = index;
    uint64_t info[6] = {0};
    uint32_t count = 6;
    if (IOConnectCallScalarMethod(connection, PECTIN_FRAMEBUFFER_INFO, &which, 1,
                                  info, &count) != KERN_SUCCESS || count != 6) return false;
    for (unsigned i = 1; i < 5; ++i)
        if (!info[i] || info[i] > UINT32_MAX) return false;
    // The scanout target holds one BGRA8 or BGR10A2 word per pixel, possibly with row padding.
    if (info[3] < 4 * info[1] || info[4] < info[3] * info[2]) return false;
    *mode = (PectinDisplayMode){info[0], info[1], info[2], info[3], info[4], (uint32_t)info[5]};
    return true;
}

static inline bool pectin_same_mode(PectinDisplayMode a, PectinDisplayMode b) {
    return a.generation == b.generation && a.width == b.width && a.height == b.height &&
           a.pitch == b.pitch && a.size == b.size;
}

// The driver keeps its buffers when the mode changes, and mapping a buffer again returns the mapping
// it already has. The kernel finds a mapping to end by memory type and ignores the address, so an unmap
// here would end the one in use. Every buffer therefore stays mapped, also for presenters that still
// write to the previous pair. At most one mapping exists for each buffer.
//
// The display can change between the metadata query and a CPU or GPU map.
// Publish only mappings bracketed by matching snapshots.
static inline uint8_t *pectin_map_plane(mach_port_t connection, unsigned index, unsigned plane,
                                        PectinDisplayMode mode) {
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    const int status = IOConnectMapMemory64(connection, PECTIN_FB_PRIMARY + 2 * index + plane,
                                             mach_task_self(), &address, &size, kIOMapAnywhere);
    uint8_t *cpu = (uint8_t *)(uintptr_t)address;
    return status == KERN_SUCCESS && size >= (uint64_t)mode.pitch * mode.height ? cpu : NULL;
}

static inline void pectin_display_back(PectinDisplay *display, mach_port_t connection) {
    if (display->cpu[1] || !display->cpu[0]) return;
    uint8_t *back = pectin_map_plane(connection, display->index, 1, display->mode);
    if (!back) return;
    PectinDisplayMode observed;
    if (pectin_display_mode(connection, display->index, &observed) && pectin_same_mode(observed, display->mode))
        display->cpu[1] = back;
}

typedef enum { PectinDisplayRetry, PectinDisplayCurrent, PectinDisplayReplaced } PectinDisplayChange;

static inline PectinDisplayChange pectin_refresh_display(PectinDisplay *display, mach_port_t connection) {
    PectinDisplayMode next, observed;
    if (!pectin_display_mode(connection, display->index, &next)) return PectinDisplayRetry;
    if (display->cpu[0] && pectin_same_mode(display->mode, next)) {
        display->mode.white = next.white;
        return PectinDisplayCurrent;
    }
    uint8_t *cpu = pectin_map_plane(connection, display->index, 0, next);
    if (!cpu) return PectinDisplayRetry;

    const uint64_t which = display->index;
    uint64_t gpu[3] = {0};
    uint32_t count = 3;
    const bool mapped = IOConnectCallScalarMethod(connection, PECTIN_FRAMEBUFFER_VA, &which, 1,
                                                  gpu, &count) == KERN_SUCCESS && count == 3 &&
                        gpu[0] && gpu[0] <= UINT32_MAX && gpu[1] && gpu[1] <= UINT32_MAX &&
                        gpu[2] >= (uint64_t)next.pitch * next.height;
    if (!pectin_display_mode(connection, display->index, &observed) || !pectin_same_mode(observed, next))
        return PectinDisplayRetry;

    display->cpu[0] = cpu;
    display->cpu[1] = NULL;
    display->mode = next;
    display->flipState = 0;
    display->handle = mapped ? (uint32_t)gpu[0] : 0;
    display->gpuVa = mapped ? (uint32_t)gpu[1] : 0;
    return PectinDisplayReplaced;
}
