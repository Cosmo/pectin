#pragma once

/* OpenGL windows. AppleMetalOpenGLRenderer draws a window's picture into IOSurfaces it gets from the device, and
 * SkyLight shows them. Both name the window by the number of its surface, which the kernel driver keeps
 * (drivers/gpu/window_surface.hpp). The interface is that of Apple's IOGPUMetalGLDrawable.
 * Unlike Apple: the buffers are made here and not in the kernel. */
extern void *IOSurfaceCreate(void *properties);
extern void *IOSurfaceLookupFromMachPort(mach_port_t port);
extern kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name);

@interface NSObject (RvWindowSurface)
+ (id)numberWithUnsignedInt:(uint32_t)value;
+ (id)dictionaryWithObjects:(const id *)objects forKeys:(const id *)keys count:(NSUInteger)count;
@end

typedef struct { uint32_t mode, width, height, port; } RvWindowSurface;
enum { RV_NO_SURFACE = (int)0xe00002bc };   /* kIOReturnError */

/* IOSurface formats of the colour depths in a surface's mode, as in IOGPUFamily */
static uint32_t rv_window_format(uint32_t mode, uint32_t *bytes) {
    static const struct { uint32_t depth, format, bytes; } formats[] = {
        { 3, '1555', 2 }, { 4, 'BGRA', 4 }, { 11, 'l64r', 8 }, { 12, 'RGhA', 8 }, { 13, 'RGfA', 16 }, { 15, 'l10r', 4 },
    };
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i)
        if (formats[i].depth == (mode & 15u)) { *bytes = formats[i].bytes; return formats[i].format; }
    return 0;
}

static BOOL rv_window_surface(uint32_t number, uint32_t index, uint32_t buffer, uint32_t size, RvWindowSurface *out) {
    const uint64_t in[] = { number, index, buffer, size };
    uint64_t words[PECTIN_WINDOW_SURFACE_WORDS] = {0};
    uint32_t count = PECTIN_WINDOW_SURFACE_WORDS;
    if (IOConnectCallScalarMethod(gDev.conn, PECTIN_WINDOW_SURFACE, in, 4, words, &count) != KERN_SUCCESS) return NO;
    *out = (RvWindowSurface){ (uint32_t)words[0], words[1] & 0xffffu, words[1] >> 16 & 0xffffu, (uint32_t)words[2] };
    return YES;
}

static void *rv_window_buffer_create(const RvWindowSurface *surface) {
    uint32_t bytes = 0;
    const uint32_t format = rv_window_format(surface->mode, &bytes);
    id number = objc_getClass("NSNumber");
    if (!format) return NULL;
    const id keys[] = { @"IOSurfaceWidth", @"IOSurfaceHeight", @"IOSurfaceBytesPerElement", @"IOSurfacePixelFormat" };
    const id values[] = { [number numberWithUnsignedInt:surface->width], [number numberWithUnsignedInt:surface->height],
                          [number numberWithUnsignedInt:bytes], [number numberWithUnsignedInt:format] };
    return IOSurfaceCreate((void *)[objc_getClass("NSDictionary") dictionaryWithObjects:values forKeys:keys count:4]);
}

/* The window's buffer, made on first use. The caller releases it. */
static void *rv_window_buffer(uint32_t number, uint32_t index) {
    RvWindowSurface surface;
    if (index >= PECTIN_WINDOW_SURFACE_BUFFERS || !rv_window_surface(number, index, 0, 0, &surface)) return NULL;
    if (!surface.port) {
        void *made = rv_window_buffer_create(&surface);
        if (!made) return NULL;
        const BOOL known = rv_window_surface(number, index, IOSurfaceGetID(made), 0, &surface);
        CFRelease(made);
        if (!known || !surface.port) return NULL;
    }
    void *buffer = IOSurfaceLookupFromMachPort(surface.port);
    mach_port_deallocate(mach_task_self(), surface.port);
    return buffer;
}

@interface PectinGLDrawable : NSObject { @public uint32_t _number; RvWindowSurface _surface; } @end
@implementation PectinGLDrawable
- (int)setDrawableSurface:(uint32_t)number mode:(uint64_t)mode colorDepthMode:(uint32_t)depth face:(uint32_t)face
                    level:(uint32_t)level volatile:(uint32_t)isVolatile fixedSource:(uint32_t)fixed
             scaleOptions:(uint32_t)options scaledWidth:(uint32_t)width scaledHeight:(uint32_t)height {
    (void)mode; (void)face; (void)level; (void)isVolatile; (void)options;
    RvWindowSurface surface = {0};
    const uint32_t size = fixed && width - 1u < 0xffffu && height - 1u < 0xffffu ? width | height << 16 : 0;
    if (number && !rv_window_surface(number, PECTIN_WINDOW_SURFACE_BUFFERS, 0, size, &surface)) return RV_NO_SURFACE;
    /* The renderer then asks for the surface's own depth and tries again with ~0. */
    if (number && depth != ~0u && depth != (surface.mode & 15u)) return RV_NO_SURFACE;
    _number = number;
    _surface = surface;
    return KERN_SUCCESS;
}
- (int)clearDrawable { _number = 0; _surface = (RvWindowSurface){0}; return KERN_SUCCESS; }
- (void *)lookupIOSurfaceAtIndex:(NSUInteger)index { return _number ? rv_window_buffer(_number, (uint32_t)index) : NULL; }
- (uint32_t)width { return _surface.width; }
- (uint32_t)height { return _surface.height; }
- (uint32_t)surfaceWidth { return _surface.width; }
- (uint32_t)surfaceHeight { return _surface.height; }
/* SkyLight shows the pictures through a CAMetalLayer, which waits for the display. */
- (int)setSwapInterval:(int)interval limit:(int)limit { (void)interval; (void)limit; return KERN_SUCCESS; }
- (int)setSwapRectX:(uint32_t)x y:(uint32_t)y w:(uint32_t)w h:(uint32_t)h { (void)x; (void)y; (void)w; (void)h; return KERN_SUCCESS; }
@end
