// Stage 1 moves a panic log out of /pram before macOS starts, or finds the watchdog's marker there. Here at
// the addresses of the Pi.
.equ PRAM, 0x7f000000
.equ KEPT, 0x42d00000
.equ SIZE, 0x100000
.equ TREE, 0x48200000

.global _start
.text
_start:
    adr     x0, stack_top
    mov     sp, x0
    ldr     x20, =TREE
    ldr     w0, =PRAM
    stp     w0, wzr, [x20, #4]        // /pram reg, only 4-byte aligned
    stp     wzr, wzr, [x20, #0x2c]
    stp     wzr, wzr, [x20, #0x34]
    str     wzr, [x20, #0x3c]
    // Random RAM: neither a copy nor a record. Half a marker is none.
    ldr     x21, =PRAM
    ldr     x22, =KEPT
    ldr     x23, =PRAM + SIZE - 16
    adr     x0, marker
    ldp     x24, x25, [x0]
    stp     x24, xzr, [x23]
    ldr     w0, =0x46554e4a
    str     w0, [x21]
    bl      keep
    ldr     w0, [x20, #0x2c]
    ldr     w1, [x22]
    orr     w0, w0, w1
    ldr     w1, [x20, #0x3c]
    orr     w0, w0, w1
    cbnz    w0, fail
    stp     xzr, x25, [x23]
    bl      keep
    ldr     w0, [x20, #0x3c]
    cbnz    w0, fail
    // The marker counts once.
    stp     x24, x25, [x23]
    bl      keep
    ldr     w0, [x20, #0x3c]
    cmp     w0, #1
    b.ne    fail
    str     wzr, [x20, #0x3c]
    bl      keep
    ldp     x0, x1, [x23]
    ldr     w2, [x20, #0x3c]
    ldr     w3, [x20, #0x2c]
    orr     x0, x0, x1
    orr     w2, w2, w3
    orr     x0, x0, x2
    cbnz    x0, fail
    // A log: each word holds its offset, the first the magic.
    mov     x0, #0
1:  str     w0, [x21, x0]
    add     x0, x0, #4
    cmp     x0, #SIZE
    b.lo    1b
    ldr     w0, =0x46554e4b
    str     w0, [x21]
    bl      keep
    ldp     w0, w1, [x20, #0x2c]
    ldp     w2, w3, [x20, #0x34]
    mov     w4, #SIZE
    cmp     w0, w22
    ccmp    w2, w4, #0, eq
    b.ne    fail
    orr     w1, w1, w3
    cbnz    w1, fail
    ldr     w0, [x21]                 // not kept a second time
    cbnz    w0, fail
    ldr     w0, [x22]
    ldr     w1, =0x46554e4b
    cmp     w0, w1
    b.ne    fail
    mov     x0, #4
2:  ldr     w1, [x22, x0]
    cmp     w1, w0
    b.ne    fail
    add     x0, x0, #4
    cmp     x0, #SIZE
    b.lo    2b
    ldr     w1, [x22, x0]             // nothing behind the copy
    cbnz    w1, fail
    // A panic before the marker was removed: only the log counts.
    ldr     w0, =0x46554e4b
    str     w0, [x21]
    stp     x24, x25, [x23]
    str     wzr, [x20, #0x2c]
    bl      keep
    ldr     w0, [x20, #0x2c]
    cmp     w0, w22
    b.ne    fail
    ldp     x0, x1, [x23]
    ldr     w2, [x20, #0x3c]
    orr     x0, x0, x1
    orr     x0, x0, x2
    cbnz    x0, fail
    adr     x0, pass
    b       print
fail:
    adr     x0, failed
print:
    mov     x2, #0x09000000
3:  ldrb    w1, [x0], #1
    cbz     w1, 4f
    str     w1, [x2]
    b       3b
4:  wfi
    b       4b

keep:
    str     x30, [sp, #-16]!
#include "keep.S"
    ldr     x30, [sp], #16
    ret

copy64:
    ldp     x3, x4, [x0], #16
    stp     x3, x4, [x1], #16
    subs    x2, x2, #16
    b.hi    copy64
    ret
puts:                                 // the real one changes x0 to x4
    mov     x1, #-1
    mov     x2, #-1
    mov     x3, #-1
    mov     x4, #-1
    ret
.ltorg
marker:        .ascii "PectinWatchdogOn"
pass:          .asciz "PASS panic log and watchdog marker\n"
failed:        .asciz "FAIL panic log\n"
msg_panic_log: .asciz ""
msg_watchdog_reset: .asciz ""
.balign 16
    .skip   256
stack_top:
