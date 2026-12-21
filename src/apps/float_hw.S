    .syntax unified
    .thumb

    .section .text.float_registers_capture, "ax"
    .align 2
    .global float_registers_capture
    .type float_registers_capture, %function
    .thumb_func
float_registers_capture:
    // r0 = input, r1 = output, r2 = test FPSCR, r3 = output FPSCR.
    push    {r4-r6, lr}
    mov     r5, r1
    mov     r6, r3
    vmrs    r4, fpscr
    vpush   {s16-s31}                  // preserve the caller's FP callee-saved registers
    vldmia  r0, {s0-s31}
    vmsr    fpscr, r2
    bl      thread_yield               // switch while all FP state is live
    vmrs    r2, fpscr
    str     r2, [r6]
    vstmia  r5, {s0-s31}
    vmsr    fpscr, r4
    vpop    {s16-s31}
    pop     {r4-r6, pc}
    .size float_registers_capture, . - float_registers_capture
