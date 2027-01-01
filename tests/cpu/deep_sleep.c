// Deep sleep through the production EL2 code on QEMU virt. An EL3 stand-in plays
// the secure firmware: it loses the interrupt controller, the console and the
// EL2 state on SYSTEM_SUSPEND. Nothing here models the Pi's own firmware.
#include "power.h"
#include <stdint.h>

#define monitor __attribute__((section(".monitor.c")))
#define guest __attribute__((section(".guest.c")))
#define REG(address) (*(volatile uint32_t *)(uintptr_t)(address))
enum { Distributor = 0x08000000, Interface = 0x08010000, Console = 0x09000000, Result = 0x09040000 };
enum { Line = 77, TreeStrings = 96, TreeBytes = 96 + 15 };

extern void _start(void), guest_resume(void), guest_second(void);
extern void monitor_leave(uint64_t entry, uint64_t first, uint64_t sixth) __attribute__((noreturn));

static volatile uint64_t entry[4], context[4];
static volatile uint32_t running[4], refuse, suspended, denied, already, second, leaving;
static volatile const char *volatile failure;

static inline uint64_t ticks(void) {
    uint64_t v;
    __asm__ volatile("isb\nmrs %0, cntpct_el0" : "=r"(v));
    return v;
}
static inline void wait(unsigned milliseconds) {
    uint64_t frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    const uint64_t begin = ticks();
    while (ticks() - begin < frequency * milliseconds / 1000) {}
}
static inline uint64_t processor(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(v));
    return v & 255;
}

monitor __attribute__((noreturn)) static void start(uint64_t address, uint64_t first) {
    __asm__ volatile("msr scr_el3, %0\nmsr vbar_el2, xzr\nmsr hcr_el2, xzr\nmsr cnthctl_el2, xzr\nisb" :: "r"(0x531ULL));
    REG(Distributor + 0x80) = UINT32_MAX;
    REG(Interface + 4) = 0xff;
    REG(Interface) = 3;
    monitor_leave(address, first, Console);
}

monitor __attribute__((noreturn)) static void pen(void) {
    const uint64_t cpu = processor();
    while (!running[cpu]) {}
    __asm__ volatile("dsb sy");
    start(entry[cpu], context[cpu]);
}

monitor __attribute__((noreturn)) void monitor_main(uint64_t cpu) {
    if (cpu) pen();
    for (unsigned i = 1; i < 32; ++i) REG(Distributor + 0x80 + 4 * i) = UINT32_MAX;
    REG(Distributor) = 3;
    // /chosen/bootloader { suspend-to-ram = <1>; }, up to the closing tokens.
    static const uint32_t tree[] = {
        0xd00dfeed, TreeBytes, 40, TreeStrings, 0, 17, 16, 0, 0, 0,
        1, 0, 1, 0x63686f73, 0x656e0000, 1, 0x626f6f74, 0x6c6f6164, 0x65720000, 3, 4, 0, 1, 9,
    };
    static const char name[] = "suspend-to-ram";
    for (unsigned i = 0; i < TreeStrings / 4; ++i) REG(FIRMWARE_TREE_PA + 4 * i) = __builtin_bswap32(tree[i]);
    for (unsigned i = 0; i < sizeof name; ++i) ((volatile char *)FIRMWARE_TREE_PA)[TreeStrings + i] = name[i];
    REG(FIRMWARE_TREE_RECORD_PA) = FIRMWARE_TREE_PA;
    REG(FIRMWARE_TREE_RECORD_PA + 4) = 0;
    REG(FIRMWARE_TREE_RECORD_PA + 8) = TreeBytes;
    start((uintptr_t)_start, 0);
}

monitor static void print(const volatile char *text) {
    while (*text) REG(Result) = (uint8_t)*text++;
}

monitor uint64_t monitor_call(uint64_t function, uint64_t a, uint64_t b, uint64_t c) {
    const uint64_t cpu = processor();
    switch (function) {
    case PSCI_FEATURES: return a == SYSTEM_SUSPEND64 ? 0 : UINT64_MAX;
    case CPU_ON64: {
        const unsigned target = a >> 8;
        if (running[target]) { ++already; return PSCI_ALREADY_ON; }
        entry[target] = b;
        context[target] = c;
        __asm__ volatile("dsb sy");
        running[target] = 1;
        return 0;
    }
    case CPU_OFF:
        wait(20); // the caller stays on for a while
        running[cpu] = 0;
        pen();
    case SYSTEM_SUSPEND64: {
        if (running[1]) { ++denied; return PSCI_DENIED; }
        if (refuse) return (uint64_t)-6;
        ++suspended;
        for (unsigned i = 0; i < 16; ++i) REG(Distributor + 0x180 + 4 * i) = UINT32_MAX;
        for (unsigned i = 8; i < 72; ++i) REG(Distributor + 0x400 + 4 * i) = REG(Distributor + 0x800 + 4 * i) = 0;
        for (unsigned i = 2; i < 18; ++i) REG(Distributor + 0xc00 + 4 * i) = 0;
        REG(Console + 0x30) = REG(Console + 0x24) = 0;
        __asm__ volatile("msr sctlr_el1, xzr\nmsr vbar_el1, xzr");
        start(a, b);
    }
    case SYSTEM_OFF:
        print(failure ? "FAIL deep sleep: " : "PASS deep sleep and wake");
        if (failure) print(failure);
        print("\n");
        for (;;) {}
    }
    return UINT64_MAX;
}

guest static uint64_t call(uint64_t function, uint64_t a, uint64_t b, uint64_t c) {
    register uint64_t x0 __asm__("x0") = function;
    register uint64_t x1 __asm__("x1") = a;
    register uint64_t x2 __asm__("x2") = b;
    register uint64_t x3 __asm__("x3") = c;
    __asm__ volatile("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

guest static void check(int good, const char *what) {
    if (good) return;
    failure = what;
    call(SYSTEM_OFF, 0, 0, 0);
}

guest static void second_on(void) {
    second = 0;
    check(!call(CPU_ON64, 1, (uintptr_t)guest_second, 0x5555), "CPU_ON failed");
    for (unsigned i = 0; !second; ++i) { check(i < 2000, "second CPU did not start"); wait(1); }
    check(second == 0x5555, "second CPU context");
}

guest static void second_off(void) {
    leaving = 1;
    while (leaving) {}
    wait(2);
}

guest void guest_other(uint64_t argument) {
    second = (uint32_t)argument;
    while (!leaving) {}
    leaving = 0;
    call(CPU_OFF, 0, 0, 0);
    failure = "CPU_OFF returned";
}

guest static void fall_asleep(uint64_t argument) {
    call(SYSTEM_SUSPEND64, (uintptr_t)guest_resume, argument, 0);
    check(0, "SYSTEM_SUSPEND returned");
}

guest static void check_state(void) {
    uint64_t control, level;
    __asm__ volatile("mrs %0, sctlr_el1\nmrs %1, currentel" : "=r"(control), "=r"(level));
    check(!(control & 1) && level == 4, "CPU state");
    check(REG(Distributor + 0x100 + 4 * (Line / 32)) >> (Line % 32) & 1, "interrupt enable");
    check(((volatile uint8_t *)(Distributor + 0x800))[Line] == 3, "interrupt targets");
    check(((volatile uint8_t *)(Distributor + 0x400))[Line] == 0xa0, "interrupt priority");
    check((REG(Distributor + 0xc00 + 4 * (Line / 16)) >> (2 * (Line % 16)) & 2) != 0, "interrupt trigger");
    check((REG(Interface) & 1) && REG(Interface + 4) >= 0xf0, "CPU interface");
    check(REG(Console + 0x24) == 26 && (REG(Console + 0x30) & 0x301) == 0x301, "console");
}

guest void guest_main(void) {
    check(!call(0x7777000d, 1, 0, 0), "deep sleep was not offered");
    REG(Console + 0x30) = 0;
    REG(Console + 0x24) = 26;
    REG(Console + 0x30) = 0x301;
    REG(Distributor + 0xc00 + 4 * (Line / 16)) = 2u << (2 * (Line % 16));
    second_on();
    check(!call(0x77770008, Line, 1, 0), "interrupt route");
    REG(Distributor + 0x100 + 4 * (Line / 32)) = 1u << (Line % 32);
    check_state();
    second_off();
    fall_asleep(1); // while the second CPU is still leaving
}

guest void guest_awake(uint64_t round) {
    check(suspended == (round < 3 ? round : 2), "suspend count");
    check_state();
    if (round == 1) {
        check(denied, "the leaving CPU was not seen");
        second_on();
        second_off();
        second_on(); // while it is still leaving
        check(already, "the leaving CPU was not seen by CPU_ON");
        second_off();
        fall_asleep(2);
    }
    if (round == 2) {
        call(0x7777000b, Line, 1, 0); // a key press while falling asleep, so it wakes at once
        fall_asleep(3);
    }
    check(call(0x7777000a, Line, 0, 0) == (round == 3), "early wake");
    refuse = 1;
    if (round < 4) fall_asleep(round + 1); // refused, so it wakes at once
    call(SYSTEM_OFF, 0, 0, 0);
}
