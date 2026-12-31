#pragma once
#include <stdint.h>

// Distributor registers that system sleep loses, in 32-bit words. The group
// registers belong to the secure firmware, which writes them again itself.
// Only word 0 of the enables is private to a CPU. Sleep is entered by CPU 0.
enum { GicLines = 512, GicEnable = 0x100 / 4, GicPriority = 0x400 / 4, GicTargets = 0x800 / 4, GicConfig = 0xc00 / 4 };

struct gic_state {
    uint32_t enable[GicLines / 32], priority[GicLines / 4], targets[GicLines / 4], config[GicLines / 16];
};

static inline void gic_save(volatile struct gic_state *state, const volatile uint32_t *bank) {
    for (unsigned i = 0; i != GicLines / 32; ++i) state->enable[i] = bank[GicEnable + i];
    for (unsigned i = 0; i != GicLines / 4; ++i) state->priority[i] = bank[GicPriority + i];
    for (unsigned i = 0; i != GicLines / 4; ++i) state->targets[i] = bank[GicTargets + i];
    for (unsigned i = 0; i != GicLines / 16; ++i) state->config[i] = bank[GicConfig + i];
}

// The trigger mode may only change while a line is disabled, so the enables
// come last. Targets 0..31 and the SGI configuration are read-only.
static inline void gic_restore(const volatile struct gic_state *state, volatile uint32_t *bank) {
    for (unsigned i = 1; i != GicLines / 16; ++i) bank[GicConfig + i] = state->config[i];
    for (unsigned i = 0; i != GicLines / 4; ++i) bank[GicPriority + i] = state->priority[i];
    for (unsigned i = 8; i != GicLines / 4; ++i) bank[GicTargets + i] = state->targets[i];
    for (unsigned i = 0; i != GicLines / 32; ++i) bank[GicEnable + i] = state->enable[i];
}
