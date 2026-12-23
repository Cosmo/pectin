// Checks which instructions tools/rosetta/hook.S changes, and that the shim knows each changed one.
#include "x86_float.h"
#include <assert.h>
#include <stdio.h>

struct buffer { uint32_t *data; uint64_t size, capacity; };
void emit_word(struct buffer *buffer, uint32_t w);

static uint32_t emitted(uint32_t w) {
    uint32_t word[1];
    struct buffer buffer = {word, 0, sizeof word};
    emit_word(&buffer, w);
    assert(buffer.size == 4);
    return word[0];
}

// Undefined on every core: the FP groups have no form with bit 31 set, and the comparisons no such opcode.
static uint32_t expected(uint32_t w) {
    const uint32_t d = w & 31, n = w >> 5 & 31, m = w >> 16 & 31, opcode = w >> 15 & 63;
    if ((w & 0xffa00c00) == 0x1e200800 && (w >> 12 & 15) < 6) return w | 1u << 31;
    if ((w & 0xffa07c00) == 0x1e204000 && d == n && d < 16 && opcode < 16 && (0xdf38 >> opcode & 1)) return w | 1u << 31;
    if (d != m || d >= 16) return w;
    if ((w & 0xffa0fc00) == 0x5e20e400) return w | 1u << 23;                          // FCMEQ
    if ((w & 0xff20fc00) == 0x7e20e400) return (w & ~(1u << 29)) | 1u << 11;          // FCMGE, FCMGT
    return w;
}

static uint32_t next(void) {
    static uint64_t state = 0x2545f4914f6cdd1dULL;
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)state;
}

static uint32_t after(const uint32_t *before, unsigned count, uint32_t w) {
    uint32_t words[8] = {0};
    struct buffer buffer = {words, 0, sizeof words};
    for (unsigned i = 0; i < count; ++i) emit_word(&buffer, before[i]);
    emit_word(&buffer, w);
    return words[count];
}

int main(void) {
    unsigned long changed = 0;
    // All instructions of the four groups, and random ones.
    const uint32_t groups[] = {0x1e200000, 0x1e600000, 0x1ea00000, 0x1ee00000, 0x5e200000, 0x5e600000, 0x5ea00000,
                               0x5ee00000, 0x7e200000, 0x7e600000, 0x7ea00000, 0x7ee00000};
    for (unsigned g = 0; g < sizeof groups / sizeof *groups; ++g) {
        for (uint32_t low = 0; low < 1u << 21; ++low) {
            const uint32_t w = groups[g] | low, got = emitted(w);
            assert(got == expected(w));
            if (got == w || w >> 10 == 0x1e224000 >> 10 || w >> 10 == 0x1e62c000 >> 10) continue;  // FCVT Sd, Sn or Dd, Dn
            ++changed;
            assert(x86_operation(got) != X86None && x86_operation(w) == X86None);
        }
    }
    for (unsigned i = 0; i < 20000000; ++i) {
        const uint32_t w = next();
        if ((w & 0x3fbffc00) != 0x131a6800) assert(emitted(w) == expected(w));
    }

    // Parity: UBFX W24, W24, #26, #1 after MRS X24, NZCV.
    const uint32_t mrs = 0xd53b4218, read_parity = 0x531a6b18, read_v = 0x531c7318, nop = 0xd503201f, mov = 0xaa0003f8;
    assert(after((uint32_t[]){mrs}, 1, read_parity) == read_v);
    assert(after((uint32_t[]){mrs, nop, nop, nop}, 4, read_parity) == read_v);
    assert(after((uint32_t[]){mrs, nop, nop, nop, nop}, 5, read_parity) == read_parity);
    assert(after((uint32_t[]){mrs, mov}, 2, read_parity) == read_parity);
    assert(after((uint32_t[]){mrs + 1}, 1, read_parity) == read_parity);
    assert(after(NULL, 0, read_parity) == read_parity);
    assert(after((uint32_t[]){mrs}, 1, 0x935a6b18) == 0x935c7318);  // SBFX X24, X24, #26, #1
    assert(after((uint32_t[]){mrs}, 1, 0x531b6f18) == 0x531b6f18);  // bit 27
    printf("PASS Rosetta hook changes %lu instructions\n", changed);
}
