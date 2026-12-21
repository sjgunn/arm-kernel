// CPU-specific half of the kernel, C part. It is the same for the Cortex-M33
// (RP2350) and the Cortex-M0+ (RP2040), which share their exception model
// and these registers. The context switch itself differs between the two,
// and is in switch_cortex_m33.S and switch_cortex_m0plus.S.

#include "arch.h"

#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/exception.h"
#include "hardware/irq.h"
#include "hardware/regs/addressmap.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "kernel.h"
#include "pico.h"
#include "pico/multicore.h"
#include "pico/unique_id.h"

// The stack of a thread that is not running, lowest address first. The saved
// stack pointer in struct thread points at r4.
//
// The CPU pushes the upper block by itself when any exception is taken and
// pops it again on exception return. isr_pendsv pushes and pops the lower
// block. (On the Cortex-M33, a thread that has used floating point has extra
// FP registers in between; a new thread has not, so they do not appear here.)
struct frame
{
    // Saved by isr_pendsv
#if PICO_RP2040
    // The RP2040 divides using a hardware divider, one per core, which holds
    // a division's operands and result in these four registers. A thread
    // switched out part-way through a division needs them back.
    uint32_t div_dividend, div_divisor, div_remainder, div_quotient;
#endif
    uint32_t r4, r5, r6, r7, r8, r9, r10, r11;
    uint32_t exc_return;
    // Saved by the CPU
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
};

// Value the CPU expects in LR on exception return to mean: go back to thread
// mode, use the process stack pointer (PSP), no floating-point state stacked.
#define EXC_RETURN_THREAD_PSP 0xfffffffdu

// The only bit that must be set in a fresh status register: Thumb state.
#define XPSR_THUMB 0x01000000u

// Bits in the CPU's own control registers, identical on both CPUs.
#define ICSR_PENDSVSET (1u << 28)   // request the PendSV exception
#define SYSTICK_ENABLE (1u << 0)    // start counting
#define SYSTICK_TICKINT (1u << 1)   // raise the SysTick exception at zero
#define SYSTICK_CLKSOURCE (1u << 2) // count system clock cycles
#define SYSTICK_MAX_RELOAD 0x00ffffffu

void *arch_init_stack(void *stack_top, void (*entry)(void *), void *arg)
{
    // The CPU requires the stack to be 8-byte aligned above its part of the frame.
    struct frame *f = (struct frame *)((uintptr_t)stack_top & ~(uintptr_t)7) - 1;

    *f = (struct frame){
        .exc_return = EXC_RETURN_THREAD_PSP,
        .r0 = (uint32_t)arg,         // first argument of entry()
        .lr = (uint32_t)thread_exit, // where entry() returns to
        .pc = (uint32_t)entry & ~1u, // where execution begins
        .xpsr = XPSR_THUMB,
    };
    return f;
}

bool arch_sp_is_below(const void *sp, const void *stack_limit)
{
    return (uintptr_t)sp < (uintptr_t)stack_limit;
}

void arch_pend_switch(void)
{
    scb_hw->icsr = ICSR_PENDSVSET;
    // Make sure the exception is taken before the next instruction runs
    __asm volatile("dsb\n isb");
}

// "Wait for event" sleeps until an interrupt arrives or any core executes
// "send event". An event sent just before the wait is remembered, so a nudge
// is never missed.
void arch_idle(void)
{
    __asm volatile("wfe");
}

void arch_wake_cores(void)
{
    __asm volatile("sev");
}

unsigned arch_core(void)
{
    return get_core_num();
}

void arch_cpu_info(struct cpu_info *info)
{
    extern char __flash_binary_start, __flash_binary_end, __end__;
#if PICO_RP2040
    info->chip = "RP2040";
    info->core = "Cortex-M0+";
    info->architecture = "ARMv6-M";
    info->fpu = false;
#else
    info->chip = "RP2350";
    info->core = "Cortex-M33";
    info->architecture = "ARMv8-M Mainline";
    info->fpu = true;
#endif
    info->board = PICO_BOARD;
    info->clock_hz = clock_get_hz(clk_sys);
    info->ram_bytes = SRAM_END - SRAM_BASE;
    info->static_ram_bytes = (uint32_t)(&__end__ - (char *)SRAM_BASE);
    info->scratch_ram_bytes = SRAM_END - SRAM_STRIPED_END;
    info->flash_bytes = PICO_FLASH_SIZE_BYTES;
    info->firmware_bytes = (uint32_t)(&__flash_binary_end - &__flash_binary_start);
    // These are read at boot; nothing here clears or changes them.
    info->reset_reason = watchdog_hw->reason;
    for (unsigned i = 0; i < 8; i++)
    {
        info->watchdog_scratch[i] = watchdog_hw->scratch[i];
    }

    // The pico-sdk reads the number once, before main() runs. On the RP2040 it
    // is the flash chip's; on the RP2350 it is the processor's own.
    static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    pico_get_unique_board_id_string(serial, sizeof serial);
    info->serial = serial;
}

uint32_t arch_micros(void)
{
    return time_us_32();
}

// The pico-sdk's linker script gives the heap all the RAM between the end of
// the program's own data and the top of main memory.
uint32_t arch_heap_size(void)
{
    extern char __end__, __HeapLimit;
    return (uint32_t)(&__HeapLimit - &__end__);
}

// One of the spinlocks the pico-sdk sets aside for an operating system. A
// spinlock is the simplest lock there is: a core that finds it taken just
// keeps trying until the other core lets go.
#define KERNEL_SPIN_LOCK spin_lock_instance(PICO_SPINLOCK_ID_OS1)

uint32_t arch_lock(void)
{
    return spin_lock_blocking(KERNEL_SPIN_LOCK);
}

void arch_unlock(uint32_t previous)
{
    spin_unlock(KERNEL_SPIN_LOCK, previous);
}

// The tick. Runs as the SysTick exception handler; defining isr_systick here
// replaces the pico-sdk's default (weak) handler.
void isr_systick(void)
{
    kernel_tick();
}

// SysTick is a 24-bit down-counter built into the CPU. It counts system clock
// cycles from the reload value to zero, raises its exception, and starts again.
static void start_tick(void)
{
    uint32_t reload = clock_get_hz(clk_sys) / 1000 * KERNEL_TICK_MS - 1;
    hard_assert(reload <= SYSTICK_MAX_RELOAD);

    systick_hw->rvr = reload;
    systick_hw->cvr = 0;
    systick_hw->csr = SYSTICK_CLKSOURCE | SYSTICK_TICKINT | SYSTICK_ENABLE;
}

// Runs once on each core. SysTick, PendSV and their priorities exist
// separately in each core, so each core sets up its own.
__attribute__((noreturn)) static void start_this_core(void)
{
    // Lowest priority for both kernel exceptions. A switch then never happens
    // in the middle of another interrupt handler, and because they share a
    // priority, the tick and the switch never interrupt each other either.
    exception_set_priority(PENDSV_EXCEPTION, PICO_LOWEST_IRQ_PRIORITY);
    exception_set_priority(SYSTICK_EXCEPTION, PICO_LOWEST_IRQ_PRIORITY);

    start_tick();

    // This core's kernel_current is still NULL, so isr_pendsv has nothing to
    // save and simply loads the core's first thread. The context that called
    // this function is abandoned.
    arch_pend_switch();

    panic("core %u: first context switch did not happen", arch_core());
}

void arch_start(void)
{
    spin_lock_claim(PICO_SPINLOCK_ID_OS1);

    // The pico-sdk wakes core 1 and has it call start_this_core() on a stack
    // of its own, which its interrupt handlers then keep using.
    multicore_launch_core1(start_this_core);

    start_this_core();
}
