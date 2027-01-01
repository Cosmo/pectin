/* The surface behind an OpenGL window: SkyLight's requests, the renderer's, and who sees which buffer. */
#include "window_surface.cpp"
#include <cassert>
#include <cstdio>

using namespace pectin;

namespace {
struct Buffer { uint32_t id, width, height; int references; } buffers[4]{};
task_t app = reinterpret_cast<task_t>(0x10), other = reinterpret_cast<task_t>(0x20);
int locks;
}
extern "C" IOLock *kpi_IOLockAlloc() { return reinterpret_cast<IOLock *>(&locks); }
extern "C" void kpi_IOLockLock(IOLock *) { assert(!locks++); }
extern "C" void kpi_IOLockUnlock(IOLock *) { assert(!--locks); }
extern "C" void kpi_OSObject_release(const OSObject *object) { --reinterpret_cast<Buffer *>(const_cast<OSObject *>(object))->references; }
extern "C" IOSurface *kpi_IOSurfaceRoot_lookupSurface(IOSurfaceRoot *, uint32_t id, task_t task) {
    for (auto &b : buffers) if (task == app && b.id == id) { ++b.references; return reinterpret_cast<IOSurface *>(&b); }
    return nullptr;
}
extern "C" uint32_t kpi_IOSurface_getWidth(const IOSurface *b) { return reinterpret_cast<const Buffer *>(b)->width; }
extern "C" uint32_t kpi_IOSurface_getHeight(const IOSurface *b) { return reinterpret_cast<const Buffer *>(b)->height; }
extern "C" IOReturn kpi_IOSurfaceRoot_copyPortNameForSurfaceInTask(IOSurfaceRoot *, task_t task, IOSurface *b, uint32_t *name) {
    assert(task == app);
    *name = 100u + reinterpret_cast<Buffer *>(b)->id;
    return kIOReturnSuccess;
}
IOSurfaceRoot *v3d::surface_root() noexcept { return reinterpret_cast<IOSurfaceRoot *>(&locks); }

static IOReturn ask(window_surface::Surface &s, uint32_t selector, uint64_t a, uint64_t b, uint64_t *out = nullptr,
                    const void *data = nullptr, uint32_t bytes = 0u) {
    const uint64_t in[] = {a, b};
    IOExternalMethodArguments args{};
    args.scalarInput = in; args.scalarInputCount = 2u;
    args.scalarOutput = out; args.scalarOutputCount = out ? 1u : 0u;
    args.structureInput = data; args.structureInputSize = bytes;
    return window_surface::call(s, selector, args);
}
static IOReturn shape(window_surface::Surface &s, int16_t w, int16_t h, uint64_t options = 2u) {
    const struct { uint32_t n; int16_t x, y, w, h; } region{0u, 0, 0, w, h};
    return ask(s, 9u, options, 0u, nullptr, &region, sizeof region);
}
static IOReturn share(task_t task, uint64_t (&out)[3], uint64_t id, uint64_t index = 2u, uint64_t buffer = 0u, uint64_t size = 0u) {
    const uint64_t in[] = {id, index, buffer, size};
    IOExternalMethodArguments args{};
    args.scalarInput = in; args.scalarInputCount = 4u; args.scalarOutput = out; args.scalarOutputCount = 3u;
    return window_surface::share(task, args);
}

int main() {
    window_surface::Surface window{}, second{};
    uint64_t out[3], port = 0u;
    constexpr uint64_t size = 320u | 240u << 16, half = 160u | 120u << 16;
    buffers[0] = {1u, 320u, 240u, 0}; buffers[1] = {2u, 320u, 240u, 0}; buffers[2] = {3u, 160u, 120u, 0};
    assert(window_surface::init());
    window_surface::open(window, app);
    window_surface::open(second, app);
    assert(ask(window, 7u, 7u, 0x4c04u) == kIOReturnSuccess && ask(second, 7u, 8u, 0x4c04u) == kIOReturnSuccess);
    assert(ask(window, 7u, 0u, 0x4c04u) == kIOReturnBadArgument && ask(window, 7u, 7u, 0x1000u) == kIOReturnBadArgument);
    assert(shape(window, 320, 240) == kIOReturnSuccess && shape(window, -1, 5) == kIOReturnBadArgument);
    assert(ask(window, 9u, 2u, 0u, nullptr, &size, 8u) == kIOReturnBadArgument);
    assert(shape(second, 0, 9) == kIOReturnSuccess && share(app, out, 8u) == kIOReturnSuccess && out[1] == (1u | 1u << 16));

    /* no picture before the renderer has a buffer, and none for another task */
    assert(ask(window, 16u, 0x14u, 0u, &port) != kIOReturnSuccess && !port);
    assert(share(other, out, 7u) == kIOReturnNotFound && share(app, out, 9u) == kIOReturnNotFound);
    assert(share(app, out, 7u, 0u) == kIOReturnSuccess && out[0] == 0x4c04u && out[1] == size && !out[2]);
    assert(share(app, out, 7u, 0u, 3u) == kIOReturnSuccess && !out[2] && !buffers[2].references);   /* wrong size */
    assert(share(app, out, 7u, 0u, 1u) == kIOReturnSuccess && out[2] == 101u);
    assert(share(app, out, 7u, 0u, 2u) == kIOReturnSuccess && out[2] == 101u && !buffers[1].references);
    assert(share(app, out, 7u, 1u, 2u) == kIOReturnSuccess && out[2] == 102u);
    assert(ask(window, 16u, 0x14u, 0u, &port) == kIOReturnSuccess && port == 101u);
    assert(ask(window, 16u, 0x14u, 1u, &port) == kIOReturnSuccess && port == 102u);
    assert(ask(window, 16u, 0x14u, 2u, &port) != kIOReturnSuccess && !port);
    assert(ask(window, 16u, 0x11u, 0u, &port) == kIOReturnBadArgument && ask(window, 5u, 0u, 0u) == kIOReturnUnsupported);

    /* the same size keeps the buffers, another one or another format drops them */
    assert(shape(window, 320, 240) == kIOReturnSuccess && buffers[0].references == 1 && buffers[1].references == 1);
    assert(share(app, out, 7u, 2u, 0u, half) == kIOReturnSuccess && out[1] == half);
    assert(!buffers[0].references && !buffers[1].references && ask(window, 16u, 0x14u, 0u, &port) != kIOReturnSuccess);
    assert(share(app, out, 7u, 0u, 3u) == kIOReturnSuccess && out[2] == 103u);
    assert(shape(window, 640, 480) == kIOReturnSuccess && buffers[2].references == 1);       /* still drawn at half */
    assert(ask(window, 7u, 7u, 0x4c0fu) == kIOReturnSuccess && !buffers[2].references);
    assert(shape(window, 320, 240, 2u | 4u) == kIOReturnSuccess && share(app, out, 7u, 0u, 1u) == kIOReturnSuccess && out[1] == size);

    window_surface::close(window);
    window_surface::close(window);
    assert(!buffers[0].references && share(app, out, 7u) == kIOReturnNotFound && shape(window, 1, 1) == kIOReturnNotOpen);
    assert(share(app, out, 8u) == kIOReturnSuccess);
    window_surface::close(second);
    assert(!locks);
    puts("PASS OpenGL window surface: size, format, buffers and owner");
}
