// Command buffers run in the order of enqueue, whatever threads encode and commit them.
// Each one depends on the result of the one before. Nothing of them stays in memory. No screen required.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

enum { COUNT = 24, ROUNDS = 12, SLOTS = 1024 };

static NSString *source =
    @"#include <metal_stdlib>\nusing namespace metal;\n"
     "kernel void next(device uint *a [[buffer(0)]], constant uint &k [[buffer(1)]],"
     " uint i [[thread_position_in_grid]]) { a[i] = a[i] * 31 + k; }\n";

int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError *err = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:source options:nil error:&err];
        id<MTLComputePipelineState> next = lib ? [d newComputePipelineStateWithFunction:
            [lib newFunctionWithName:@"next"] error:&err] : nil;
        if (!next) { NSLog(@"%@", err); return 1; }
        uint32_t want = 0;
        for (uint32_t i = 0; i < COUNT; ++i) want = want * 31 + i + 1;
        const char *names[] = { "first to last", "last to first", "on threads", "on threads, one waits for an event" };
        int failed = 0;
        for (int way = 0; way < 4; ++way) {
            int wrong = 0, left = 0;
            for (int round = 0; round < ROUNDS; ++round) {
                __weak id<MTLBuffer> kept;
                @autoreleasepool {
                    id<MTLCommandQueue> queue = [d newCommandQueue];
                    id<MTLBuffer> data = [d newBufferWithLength:SLOTS * 4 options:MTLResourceStorageModeShared];
                    kept = data;
                    id<MTLSharedEvent> event = [d newSharedEvent];
                    NSMutableArray<id<MTLCommandBuffer>> *all = [NSMutableArray new];
                    NSMutableArray<NSNumber *> *finished = [NSMutableArray new];
                    dispatch_group_t handlers = dispatch_group_create();
                    for (int i = 0; i < COUNT; ++i) {
                        id<MTLCommandBuffer> cb = [queue commandBuffer];
                        dispatch_group_enter(handlers);
                        [cb addCompletedHandler:^(__unused id<MTLCommandBuffer> done) {
                            @synchronized (finished) { [finished addObject:@(i)]; }
                            dispatch_group_leave(handlers);
                        }];
                        [cb enqueue];
                        [all addObject:cb];
                    }
                    void (^encode)(size_t) = ^(size_t step) {
                        const uint32_t i = way == 0 ? (uint32_t)step : way == 1 ? COUNT - 1 - (uint32_t)step
                                         : (uint32_t)(step * 7 + (size_t)round) % COUNT;
                        const uint32_t k = i + 1;
                        id<MTLCommandBuffer> cb = all[i];
                        if (way == 3 && i == 5) [cb encodeWaitForEvent:event value:1];
                        id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
                        [e setComputePipelineState:next];
                        [e setBuffer:data offset:0 atIndex:0];
                        [e setBytes:&k length:sizeof(k) atIndex:1];
                        [e dispatchThreads:MTLSizeMake(SLOTS, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                        [e endEncoding];
                        [cb commit];
                    };
                    if (way < 2) for (size_t step = 0; step < COUNT; ++step) encode(step);
                    else dispatch_apply(COUNT, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), encode);
                    BOOL ok = YES;
                    if (way == 3) {
                        usleep(3000);
                        ok &= all[5].status < MTLCommandBufferStatusCompleted && all[9].status < MTLCommandBufferStatusCompleted;
                        event.signaledValue = 1;
                    }
                    queue = nil;
                    [all[COUNT - 1] waitUntilCompleted];
                    dispatch_group_wait(handlers, DISPATCH_TIME_FOREVER);
                    for (int i = 0; i < COUNT; ++i)
                        ok &= all[i].status == MTLCommandBufferStatusCompleted && finished[i].intValue == i;
                    const uint32_t *got = data.contents;
                    for (int i = 0; i < SLOTS; ++i) ok &= got[i] == want;
                    wrong += !ok;
                }
                for (int i = 0; kept && i < 1000; ++i) usleep(1000);
                left += kept != nil;
            }
            printf("%s %s: %d of %d rounds wrong, %d buffers left\n", wrong || left ? "FAIL" : "PASS", names[way],
                   wrong, ROUNDS, left);
            failed |= wrong | left;
        }
        return failed != 0;
    }
}
