// The translator's emit_word with the hook of tools/rosetta in front of it.
#include "../../tools/rosetta/hook.S"

.globl _emit_word
.balign 4
_emit_word:
emit_word:
    b       hook
    stp     x29, x30, [sp, #16]
    add     x29, sp, #16
    mov     x20, x1
    mov     x19, x0
    ldr     x8, [x19, #8]
    ldr     x9, [x19]
    str     w20, [x9, x8]
    add     x8, x8, #4
    str     x8, [x19, #8]
    ldp     x29, x30, [sp, #16]
    ldp     x20, x19, [sp], #32
    ret
