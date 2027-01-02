// Makes chosen calls to the GPU driver fail, as if the kernel had refused them. For failed_jobs.m.
#include "../../drivers/gpu/jobs.h"
#include <IOKit/IOKitLib.h>
#include <stdatomic.h>

_Atomic int watching;             // count, and let call number 'failing' of a kind fail
int failing, failing_kind;        // kind 0: cache syncs, 1: compute jobs
_Atomic int calls[2], jobs_after; // the calls of each kind, and the jobs after the one that failed
static _Atomic int failed;

void watch(int kind, int call) {
    calls[0] = calls[1] = jobs_after = failed = 0;
    failing_kind = kind;
    failing = call;
    watching = 1;
}

static int fails(uint32_t method) {
    const int kind = method == PECTIN_SYNC_BUFFER ? 0 : method == PECTIN_SUBMIT_CSD || method == PECTIN_SUBMIT_CSD2 ? 1 : -1;
    if (!watching || kind < 0) return 0;
    if (kind == 1 && failed) ++jobs_after;
    if (++calls[kind] != failing || kind != failing_kind) return 0;
    return failed = 1;
}

static kern_return_t scalar_method(mach_port_t c, uint32_t method, const uint64_t *in, uint32_t ins, uint64_t *out, uint32_t *outs) {
    return fails(method) ? kIOReturnIOError : IOConnectCallScalarMethod(c, method, in, ins, out, outs);
}

static kern_return_t any_method(mach_port_t c, uint32_t method, const uint64_t *in, uint32_t ins, const void *data, size_t bytes,
                                uint64_t *out, uint32_t *outs, void *result, size_t *room) {
    return fails(method) ? kIOReturnIOError : IOConnectCallMethod(c, method, in, ins, data, bytes, out, outs, result, room);
}

__attribute__((used, section("__DATA,__interpose"))) static const struct { const void *new, *old; } kReplaced[] = {
    {(const void *)scalar_method, (const void *)IOConnectCallScalarMethod},
    {(const void *)any_method, (const void *)IOConnectCallMethod}};
