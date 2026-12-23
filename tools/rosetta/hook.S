// Runs in front of emit_word, the function of Rosetta's translator that appends one Arm instruction to
// the translated code: x0 = {data, size, capacity}, w1 = instruction. x8 to x10, x16, x17 and the flags are
// free here. The changed instructions have the same registers and are undefined on every core. The EL1 shim
// emulates them (kernel/translation/x86_float.h). From Project Malum (Cam396).
//
// Rosetta keeps XMM0 to XMM15 in v0 to v15. An instruction with one input, or a comparison, only has to
// keep the upper part of its destination when it writes over an XMM register in place.
.macro mov32 register, value
    mov     \register, #(\value & 0xffff)
    movk    \register, #(\value >> 16), lsl #16
.endm
.macro unless_matches mask, value, target
    mov32   w16, \mask
    and     w17, w1, w16
    mov32   w16, \value
    cmp     w17, w16
    b.ne    \target
.endm
.macro unless_in_place position, target
    and     w16, w1, #31
    ubfx    w17, w1, #\position, #5
    cmp     w16, w17
    b.ne    \target
    tbnz    w16, #4, \target
.endm

hook:
    unless_matches 0xffa00c00, 0x1e200800, 1f       // FMUL FDIV FADD FSUB FMAX FMIN
    ubfx    w17, w1, #12, #4
    cmp     w17, #5
    b.hi    emit
    orr     w1, w1, #0x80000000
    b       emit

1:  unless_matches 0xffa07c00, 0x1e204000, 2f       // FSQRT FCVT FRINTN/P/M/Z/A/X/I
    unless_in_place 5, emit
    ubfx    w17, w1, #15, #6
    cmp     w17, #15
    b.hi    emit
    mov     w16, #0xdf38
    lsr     w16, w16, w17
    tbz     w16, #0, emit
    orr     w1, w1, #0x80000000
    b       emit

2:  unless_matches 0xdf20fc00, 0x5e20e400, 4f       // scalar FCMEQ FCMGE FCMGT
    unless_in_place 16, emit
    tbnz    w1, #29, 3f
    orr     w1, w1, #0x800000
    b       emit
3:  and     w1, w1, #0xdfffffff
    orr     w1, w1, #0x800
    b       emit

    // UBFX or SBFX of bit 26 after MRS NZCV reads the x86 parity flag, which only Apple cores have there.
    // Read bit 28 (V) instead, where the shim leaves "unordered" after an FP comparison.
4:  unless_matches 0x3fbffc00, 0x131a6800, emit
    ldp     x8, x9, [x0]
    ubfx    w10, w1, #5, #5
    mov32   w16, 0xd53b4200
    orr     w10, w10, w16                           // MRS Xn, NZCV
    mov     w16, #4                                 // instructions to look back
5:  cbz     x9, emit
    sub     x9, x9, #4
    ldr     w17, [x8, x9]
    eor     w17, w17, w10
    cbz     w17, 6f
    tst     w17, #31
    b.eq    emit                                    // something else wrote the register
    subs    w16, w16, #1
    b.ne    5b
    b       emit
6:  mov32   w16, 0x00020800                         // both bit positions from 26 to 28
    add     w1, w1, w16

emit:
    stp     x20, x19, [sp, #-32]!                   // the instruction that this hook replaced
    b       emit_word + 4
