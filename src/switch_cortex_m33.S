// The context switch. Runs as the PendSV exception handler; defining
// isr_pendsv here replaces the pico-sdk's default (weak) handler.
//
// On entry the CPU has already pushed r0-r3, r12, lr, pc and xPSR onto the
// outgoing thread's stack, and switched to the main stack (MSP) for the
// handler itself. Threads run on the process stack (PSP).
//
// LR holds an EXC_RETURN code, not a return address. It records how to get
// back to the interrupted thread, so it is saved and restored per thread.
// Bit 4 of it is clear if the thread has floating-point state.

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
    ldr     r3, =kernel_current
    ldr     r2, [r3, r1, lsl #2]        // r2 = this core's outgoing thread, or NULL
    cbz     r2, 1f

    mrs     r0, psp                     // r0 = outgoing thread's stack pointer
    tst     lr, #0x10
    it      eq
    vstmdbeq r0!, {s16-s31}             // FP registers the CPU did not push
    stmdb   r0!, {r4-r11, lr}           // registers the CPU did not push
    str     r0, [r2, #ARCH_THREAD_SP_OFFSET]

1:
    // ---- Choose the next thread (C code, kernel.c) ----
    bl      kernel_pick_next            // r0 = incoming thread

    // ---- Restore the incoming thread ----
    ldr     r1, [r0, #ARCH_THREAD_STACK_LIMIT_OFFSET]
    ldr     r0, [r0, #ARCH_THREAD_SP_OFFSET]
    ldmia   r0!, {r4-r11, lr}
    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psplim, r1                  // CPU faults if the thread overflows its stack
    msr     psp, r0

    // Exception return: the CPU pops r0-r3, r12, lr, pc and xPSR from the
    // incoming thread's stack, which resumes it where it left off.
    bx      lr

    .size isr_pendsv, . - isr_pendsv
