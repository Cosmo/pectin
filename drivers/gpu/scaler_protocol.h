#pragma once
/* What WindowServer's IOSurfaceAccelerator.framework asks of the scaler, and how the kernel hands that on to
 * PectinMetal. The layout is that of AppleM2ScalerCSCDriver's TransformSurfaceData in 26B131. */
#ifdef __cplusplus
#include <stdint.h>
#else
typedef __UINT32_TYPE__ uint32_t;
typedef __UINT64_TYPE__ uint64_t;
#endif

enum {
    PECTIN_SCALER_TRANSFORM = 1,   /* Apple's: PectinScalerRequest */
    PECTIN_SCALER_PROPERTIES = 10, /* Apple's: priority and share of the time, nothing to do here */
    PECTIN_SCALER_TAKE = 100,      /* sleeps until there is a request -> PectinScalerJob */
    PECTIN_SCALER_DONE = 101,      /* scalarIn[0]=number, [1]=IOReturn */
};

#define PECTIN_SCALER_FLIP_X (1ull << 0)
#define PECTIN_SCALER_FLIP_Y (1ull << 1)
#define PECTIN_SCALER_ROTATE (0x3cull)
#define PECTIN_SCALER_FILL (1ull << 49)   /* the destination rectangle gets one color, without the source */

typedef struct {
    uint32_t port, unused;             /* of an IOSurfaceSharedEvent, 0 for none */
    uint64_t wait, signal;
} PectinScalerEvent;

typedef struct {
    uint32_t source, destination;      /* IOSurface IDs */
    uint64_t callback, context, info;  /* no callback: the call returns when the picture is there */
    uint64_t options;
    uint64_t from[4];                  /* x, y, width, height in 1/65536 pixel, all 0 for the whole surface */
    uint32_t sourceSize[2];
    uint64_t swap[2];
    uint32_t to[4];                    /* as from, in pixels */
    uint32_t destinationSize[2];
    PectinScalerEvent sourceEvent, destinationEvent;
    uint32_t unused[9];
    uint16_t fill[4];                  /* alpha, red, green, blue */
    uint32_t rest[55];
} PectinScalerRequest;

typedef struct {
    uint32_t number, ticket;           /* ticket: from awaited_open, 0 for none */
    PectinScalerRequest request;
} PectinScalerJob;

#ifdef __cplusplus
static_assert(sizeof(PectinScalerRequest) == 432 && __builtin_offsetof(PectinScalerRequest, from) == 0x28 &&
              __builtin_offsetof(PectinScalerRequest, to) == 0x60 && __builtin_offsetof(PectinScalerRequest, sourceEvent) == 0x78 &&
              __builtin_offsetof(PectinScalerRequest, fill) == 0xcc);
#else
_Static_assert(sizeof(PectinScalerRequest) == 432 && __builtin_offsetof(PectinScalerRequest, from) == 0x28 &&
               __builtin_offsetof(PectinScalerRequest, to) == 0x60 && __builtin_offsetof(PectinScalerRequest, sourceEvent) == 0x78 &&
               __builtin_offsetof(PectinScalerRequest, fill) == 0xcc, "layout");
#endif
