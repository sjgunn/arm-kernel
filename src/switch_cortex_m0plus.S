// The context switch for the Cortex-M0+ (RP2040). Runs as the PendSV
// exception handler; defining isr_pendsv here replaces the pico-sdk's default
// (weak) handler.
//
// It does the same job as switch_cortex_m33.S, and the layout it leaves on a
// thread's stack is struct frame in arch_cortex_m.c. It is longer for two
// reasons. This CPU's instructions can only save and load r0-r7 directly, so
// r8-r11 and lr are copied through r4-r7. And the RP2040 divides with a
// hardware divider whose registers have to be saved and restored like the
// CPU's own. There are no floating-point registers to save, and no
// stack-limit register to set.
//
// On entry the CPU has already pushed r0-r3, r12, lr, pc and xPSR onto the
// outgoing thread's stack, and switched to the main stack (MSP) for the
// handler itself. Threads run on the process stack (PSP).
//
// LR holds an EXC_RETURN code, not a return address. It records how to get
// back to the interrupted thread, so it is saved and restored per thread.

#include "arch.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/sio.h"

    .syntax unified
    .thumb

    .section .text.isr_pendsv, "ax"
    .align 2
    .global isr_pendsv
    .type isr_pendsv, %function
    .thumb_func
isr_pendsv:
    // ---- Save the outgoing thread (skipped on the very first switch) ----
    ldr     r1, =(SIO_BASE + SIO_CPUID_OFFSET)
    ldr     r1, [r1]                    // r1 = this core's number, 0 or 1
    lsls    r1, #2                      // times 4: each table entry is one pointer
    ldr     r3, =kernel_current
    ldr     r2, [r3, r1]                // r2 = this core's outgoing thread, or NULL
    cmp     r2, #0
    beq     1f

    mrs     r0, psp                     // r0 = outgoing thread's stack pointer
    subs    r0, #52                     // make room for the divider, r4-r11 and lr
    str     r0, [r2, #ARCH_THREAD_SP_OFFSET]

    ldr     r3, =SIO_BASE
    ldr     r1, [r3, #SIO_DIV_UDIVIDEND_OFFSET]
    ldr     r2, [r3, #SIO_DIV_UDIVISOR_OFFSET]
    stmia   r0!, {r1, r2}               // store the divider's operands
    ldr     r1, [r3, #SIO_DIV_REMAINDER_OFFSET]
    ldr     r2, [r3, #SIO_DIV_QUOTIENT_OFFSET]
    stmia   r0!, {r1, r2}               // store the divider's result

    stmia   r0!, {r4-r7}                // store r4-r7
    mov     r4, r8
    mov     r5, r9
    mov     r6, r10
    mov     r7, r11
    stmia   r0!, {r4-r7}                // store r8-r11
    mov     r4, lr
    str     r4, [r0]                    // store lr (the EXC_RETURN code)

1:
    // ---- Choose the next thread (C code, kernel.c) ----
    bl      kernel_pick_next            // r0 = incoming thread

    // ---- Restore the incoming thread ----
    ldr     r0, [r0, #ARCH_THREAD_SP_OFFSET]

    ldr     r3, =SIO_BASE
    ldmia   r0!, {r1, r2}
    str     r1, [r3, #SIO_DIV_UDIVIDEND_OFFSET]
    str     r2, [r3, #SIO_DIV_UDIVISOR_OFFSET]  // load the divider's operands
    ldmia   r0!, {r1, r2}
    str     r1, [r3, #SIO_DIV_REMAINDER_OFFSET]
    str     r2, [r3, #SIO_DIV_QUOTIENT_OFFSET]  // load the divider's result

    adds    r0, #16                     // skip r4-r7 for now
    ldmia   r0!, {r4-r7}                // load r8-r11
    mov     r8, r4
    mov     r9, r5
    mov     r10, r6
    mov     r11, r7
    ldr     r1, [r0]                    // r1 = the thread's EXC_RETURN code
    adds    r0, #4                      // r0 = stack pointer once all nine are popped
    msr     psp, r0
    subs    r0, #36                     // back to the start
    ldmia   r0!, {r4-r7}                // load r4-r7

    // Exception return: the CPU pops r0-r3, r12, lr, pc and xPSR from the
    // incoming thread's stack, which resumes it where it left off.
    bx      r1

    .size isr_pendsv, . - isr_pendsv
