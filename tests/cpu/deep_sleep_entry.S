// EL3 stand-in for the secure firmware on QEMU virt, and the EL1 guest entry.
.section .monitor, "ax"
.global monitor_entry, monitor_leave
monitor_entry:
    mrs x0, mpidr_el1
    and x0, x0, #0xff
    adr x1, monitor_stacks_end
    sub x1, x1, x0, lsl #12
    mov sp, x1
    adr x1, monitor_vectors
    msr vbar_el3, x1
    isb
    b monitor_main

// x0 = entry, x1 = first argument, x2 = sixth argument. Enters EL2h.
monitor_leave:
    msr elr_el3, x0
    mov x3, #0x3c9
    msr spsr_el3, x3
    mov x0, x1
    mov x5, x2
    eret

.balign 2048
monitor_vectors:
.org monitor_vectors + 0x400
    stp x1, x2, [sp, #-16]!
    stp x3, x4, [sp, #-16]!
    stp x5, x6, [sp, #-16]!
    stp x7, x8, [sp, #-16]!
    stp x9, x10, [sp, #-16]!
    stp x11, x12, [sp, #-16]!
    stp x13, x14, [sp, #-16]!
    stp x15, x16, [sp, #-16]!
    stp x17, x18, [sp, #-16]!
    stp x29, x30, [sp, #-16]!
    bl monitor_call
    ldp x29, x30, [sp], #16
    ldp x17, x18, [sp], #16
    ldp x15, x16, [sp], #16
    ldp x13, x14, [sp], #16
    ldp x11, x12, [sp], #16
    ldp x9, x10, [sp], #16
    ldp x7, x8, [sp], #16
    ldp x5, x6, [sp], #16
    ldp x3, x4, [sp], #16
    ldp x1, x2, [sp], #16
    eret
.balign 4096
    .skip 4 * 4096
monitor_stacks_end:

.section .guest, "ax"
.global guest_entry, guest_resume, guest_second
guest_entry:
    adr x1, guest_stacks_end
    mov sp, x1
    b guest_main
guest_resume:
    adr x1, guest_stacks_end
    mov sp, x1
    b guest_awake
guest_second:
    adr x1, guest_stacks_end - 4096
    mov sp, x1
    b guest_other
.balign 4096
    .skip 2 * 4096
guest_stacks_end:
