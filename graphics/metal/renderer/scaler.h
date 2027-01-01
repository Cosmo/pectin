#pragma once
#include "context.h"
#include "../../../drivers/gpu/scaler_protocol.h"

// WindowServer copies the picture of a mirrored display with the scaler of the Mac. The kernel announces one
// (drivers/gpu/scaler_service.cpp), and this thread is what does the work: it sleeps there until QuartzCore wants a
// copy, has it drawn on the GPU and reports back.
typedef kern_return_t (*PectinScalerDraw)(void *context, const PectinScalerRequest *request);

// Returns when the kernel has no scaler or ends the wait for good.
static inline kern_return_t pectin_follow_scaler(mach_port_t drawing, PectinScalerDraw draw, void *context) {
    const mach_port_t service = IOServiceGetMatchingService(0, IOServiceMatching("AppleM2ScalerParavirtDriver"));
    if (!service) return (kern_return_t)0xe00002c0;   // kIOReturnNoDevice
    mach_port_t scaler = 0;
    kern_return_t kr = IOServiceOpen(service, mach_task_self(), 1, &scaler);
    IOObjectRelease(service);
    while (kr == KERN_SUCCESS) {
        PectinScalerJob job;
        size_t size = sizeof(job);
        kr = IOConnectCallStructMethod(scaler, PECTIN_SCALER_TAKE, NULL, 0, &job, &size);
        if (kr == (kern_return_t)0xe00002eb) {   // kIOReturnAborted
            kr = KERN_SUCCESS;
            continue;
        }
        if (kr != KERN_SUCCESS) break;
        const kern_return_t drawn = draw(context, &job.request);
        if (job.ticket) {   // now a swap of this surface may go ahead
            const uint64_t in[5] = {5, job.request.destination, job.ticket, 0, 0};
            IOConnectCallScalarMethod(drawing, PECTIN_DIRECT_SCANOUT, in, 5, NULL, NULL);
        }
        const uint64_t done[2] = {job.number, (uint32_t)drawn};
        kr = IOConnectCallScalarMethod(scaler, PECTIN_SCALER_DONE, done, 2, NULL, NULL);
        if (kr == (kern_return_t)0xe00002f0) kr = KERN_SUCCESS;   // kIOReturnNotFound: its caller is gone
    }
    if (scaler) IOServiceClose(scaler);
    return kr;
}
