// The same loss as in lost_request.c, reached with public dispatch calls only. Queue I targets queue Q, both serial.
// While one thread leaves Q, on which a block waits, two others call dispatch_sync() on I. The second guesses that the first
// runs Q. Without the change in kernel/patch.py all of them stop for good, on a Mac after about a second.
// xcrun clang -O2 -Wall -Wextra -Werror sync_race.c -o sync-race && ./sync-race 30
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static dispatch_queue_t outer, inner;
static _Atomic long started, opened, holding, leaving, ran;    // number of the round that got there
static _Atomic long entered[3], finished[3];
static _Atomic unsigned delay[3];
static _Atomic mach_port_t holder;

static uint64_t now(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static void spin(unsigned nanoseconds) {
    for (uint64_t start = now(); now() - start < nanoseconds;) {
    }
}

static void gate(void *round) {
    while (opened < (long)round) {
    }
}

static void hold(void *round) {
    holding = (long)round;
    while (leaving < (long)round) {
    }
    spin(delay[0]);
}

static void waiting_block(void *round) {
    ran = (long)round;
}

static void nothing(void *unused) {
    (void)unused;
}

static void *caller(void *number) {
    long index = (long)number;
    if (index == 0) {
        holder = pthread_mach_thread_np(pthread_self());
    }
    for (long round = 1;; round++) {
        while (started < round) {
            usleep(2);
        }
        entered[index] = round;
        if (index == 0) {
            dispatch_sync_f(outer, (void *)round, hold);
        } else {
            while (leaving < round) {
            }
            spin(delay[index]);
            dispatch_sync_f(inner, NULL, nothing);
        }
        finished[index] = round;
    }
    return NULL;
}

static int holder_sleeps(void) {
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    return thread_info(holder, THREAD_BASIC_INFO, (thread_info_t)&info, &count) == KERN_SUCCESS &&
        info.run_state == TH_STATE_WAITING;
}

int main(int argc, char **argv) {
    uint64_t length = (argc > 1 ? strtoull(argv[1], NULL, 10) : 30) * NSEC_PER_SEC, start = now();
    unsigned random = 12345;
    long round = 0;

    outer = dispatch_queue_create("outer", NULL);
    inner = dispatch_queue_create_with_target("inner", NULL, outer);
    for (long index = 0; index < 3; index++) {
        pthread_t thread;
        pthread_create(&thread, NULL, caller, (void *)index);
    }
    while (!holder) {
        usleep(10);
    }
    while (now() - start < length) {
        round++;
        random ^= random << 13, random ^= random >> 17, random ^= random << 5;
        delay[0] = (random >> 4) % 3000;
        delay[1] = (random >> 12) % 3000;
        delay[2] = delay[1] + (random >> 20) % 1000;

        dispatch_async_f(outer, (void *)round, gate);
        started = round;
        while (entered[0] < round) {
        }
        spin(1500);
        while (!holder_sleeps()) {      // it waits for the gate, so it gets the queue handed over
        }
        dispatch_async_f(outer, (void *)round, waiting_block);
        while (entered[1] < round || entered[2] < round) {
        }
        opened = round;
        while (holding < round) {
        }
        spin(2000);
        leaving = round;

        for (uint64_t since = now(); ran < round || finished[0] < round || finished[1] < round || finished[2] < round;) {
            if (now() - since > 3 * NSEC_PER_SEC) {
                printf("sync-race: STOPPED FOR GOOD in round %ld, %.1f s after the start\n", round, (since - start) / 1e9);
                return 1;
            }
            if (now() - since > 50000) {
                usleep(10);
            }
        }
    }
    printf("sync-race: right, %ld rounds\n", round);
    return 0;
}
