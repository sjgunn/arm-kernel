// CPU-specific half of the kernel for the RP2350 Cortex-M33.

#include "arch.h"

#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/exception.h"
#include "hardware/irq.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/m33.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "kernel.h"
#include "pico.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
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

// Bits in the CPU's own control registers.
#define ICSR_PENDSVSET (1u << 28) // request the PendSV exception
#define SYSTICK_ENABLE (1u << 0) // start counting
#define SYSTICK_TICKINT (1u << 1) // raise the SysTick exception at zero
#define SYSTICK_CLKSOURCE (1u << 2) // count system clock cycles
#define SYSTICK_MAX_RELOAD 0x00ffffffu
#define CONTROL_NPRIV (1u << 0)
#define CFSR_MMARVALID (1u << 7)

#define MPU_FLASH_REGION 0
#define MPU_STACK_REGION 1
#define MPU_HEAP_REGION 2
#define MPU_SHARED_REGION 3
#define MPU_REG(offset) (*(volatile uint32_t *)(PPB_BASE + (offset)))
#define MPU_RW (1u << M33_MPU_RBAR_AP_LSB)
#define MPU_RO (3u << M33_MPU_RBAR_AP_LSB)
#define MPU_INNER_SHAREABLE (3u << M33_MPU_RBAR_SH_LSB)

static void mpu_region(unsigned region, uintptr_t base, size_t size, bool writable)
{
    MPU_REG(M33_MPU_RNR_OFFSET) = region;
    MPU_REG(M33_MPU_RLAR_OFFSET) = 0;
    if (size)
    {
        hard_assert(base % 32 == 0 && size % 32 == 0 && size >= 32);
        MPU_REG(M33_MPU_RBAR_OFFSET) = base | MPU_INNER_SHAREABLE | (writable ? MPU_RW : MPU_RO) |
                                       (writable ? M33_MPU_RBAR_XN_BITS : 0);
        MPU_REG(M33_MPU_RLAR_OFFSET) = ((base + size - 1) & M33_MPU_RLAR_LIMIT_BITS) | M33_MPU_RLAR_EN_BITS;
    }
}

static void mpu_init(void)
{
    hard_assert((MPU_REG(M33_MPU_TYPE_OFFSET) & M33_MPU_TYPE_DREGION_BITS) >> M33_MPU_TYPE_DREGION_LSB == 8);
    MPU_REG(M33_MPU_CTRL_OFFSET) = 0;
    for (unsigned i = 0; i < 8; i++)
    {
        mpu_region(i, 0, 0, false);
    }

    MPU_REG(M33_MPU_MAIR0_OFFSET) = 0x44; // normal, non-cacheable
    mpu_region(MPU_FLASH_REGION, XIP_BASE, PICO_FLASH_SIZE_BYTES, false);
    size_t shared_size;
    void *shared = kernel_shared_region(&shared_size);
    mpu_region(MPU_SHARED_REGION, (uintptr_t)shared, shared_size, true);
    MPU_REG(M33_MPU_CTRL_OFFSET) = M33_MPU_CTRL_PRIVDEFENA_BITS | M33_MPU_CTRL_ENABLE_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
}

void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size)
{
    mpu_region(MPU_STACK_REGION, stack, stack_size, true);
    mpu_region(MPU_HEAP_REGION, heap, heap_size, true);
    __asm volatile("dsb\n isb" : : : "memory");
}

bool arch_flash_contains(uintptr_t address, size_t size)
{
    return address >= XIP_BASE && address - XIP_BASE <= PICO_FLASH_SIZE_BYTES &&
           size <= PICO_FLASH_SIZE_BYTES - (address - XIP_BASE);
}

void arch_usbboot(void)
{
    reset_usb_boot(0, 0);
    panic("usbboot returned");
}

void *arch_init_stack(void *stack_top, void (*entry)(void *), void *arg)
{
    // The CPU requires the stack to be 8-byte aligned above its part of the frame.
    struct frame *f = (struct frame *)((uintptr_t)stack_top & ~(uintptr_t)7) - 1;

    *f = (struct frame){
        .exc_return = EXC_RETURN_THREAD_PSP,
        .r0 = (uint32_t)arg, // first argument of entry()
        .lr = (uint32_t)process_exit, // where entry() returns to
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

bool arch_privileged(void)
{
    uint32_t ipsr, control;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    __asm volatile("mrs %0, control" : "=r"(control));
    return ipsr || !(control & CONTROL_NPRIV);
}

void arch_set_privilege(bool privileged)
{
    uint32_t control;
    __asm volatile("mrs %0, control" : "=r"(control));
    if (privileged)
    {
        control &= ~CONTROL_NPRIV;
    }

    else
    {
        control |= CONTROL_NPRIV;
    }

    __asm volatile("msr control, %0\n isb" : : "r"(control) : "memory");
}

uintptr_t arch_syscall(enum kernel_syscall number, uintptr_t a, uintptr_t b, uintptr_t c)
{
    register uintptr_t r0 __asm("r0") = number;
    register uintptr_t r1 __asm("r1") = a;
    register uintptr_t r2 __asm("r2") = b;
    register uintptr_t r3 __asm("r3") = c;
    __asm volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3) : "memory");
    return r0;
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
    info->chip = "RP2350";
    info->core = "Cortex-M33";
    info->architecture = "ARMv8-M Mainline";
    info->fpu = true;
    info->mpu_regions = (MPU_REG(M33_MPU_TYPE_OFFSET) & M33_MPU_TYPE_DREGION_BITS) >> M33_MPU_TYPE_DREGION_LSB;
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

    // The pico-sdk reads the processor's unique number once before main() runs.
    pico_get_unique_board_id_string(info->serial_storage, sizeof info->serial_storage);
    info->serial = info->serial_storage;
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

void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used)
{
    extern char __StackBottom, __StackTop, __StackOneBottom, __StackOneTop;
    uintptr_t bottom = core == 0 ? (uintptr_t)&__StackBottom : (uintptr_t)&__StackOneBottom;
    uintptr_t top = core == 0 ? (uintptr_t)&__StackTop : (uintptr_t)&__StackOneTop;
    *size = (uint32_t)(top - bottom);
    *used = 0;
    if (core == arch_core())
    {
        uintptr_t sp;
        __asm volatile("mrs %0, msp" : "=r"(sp));
        if (sp >= bottom && sp <= top)
        {
            *used = (uint32_t)(top - sp);
        }
    }
}

// One of the spinlocks the pico-sdk sets aside for an operating system. A
// spinlock is the simplest lock there is: a core that finds it taken just
// keeps trying until the other core lets go.
#define KERNEL_SPIN_LOCK spin_lock_instance(PICO_SPINLOCK_ID_OS1)
#define HEAP_SPIN_LOCK spin_lock_instance(PICO_SPINLOCK_ID_OS2)

uint32_t arch_lock(void)
{
    return spin_lock_blocking(KERNEL_SPIN_LOCK);
}

void arch_unlock(uint32_t previous)
{
    spin_unlock(KERNEL_SPIN_LOCK, previous);
}

uint32_t arch_heap_lock(void)
{
    return spin_lock_blocking(HEAP_SPIN_LOCK);
}

void arch_heap_unlock(uint32_t previous)
{
    spin_unlock(HEAP_SPIN_LOCK, previous);
}

// The tick. Runs as the SysTick exception handler; defining isr_systick here
// replaces the pico-sdk's default (weak) handler.
void isr_systick(void)
{
    kernel_tick();
}

static uint32_t fault_pc(const uint32_t *frame)
{
    uintptr_t address = (uintptr_t)frame;
    if (address % 4 || address < SRAM_BASE || address > SRAM_END - 8 * sizeof(uint32_t))
    {
        return 0;
    }

    return frame[6];
}

static uint32_t fault_address(uint32_t cfsr)
{
    if (cfsr & CFSR_MMARVALID)
    {
        return scb_hw->mmfar;
    }

    if (cfsr & M33_CFSR_BFSR_BFARVALID_BITS)
    {
        return scb_hw->bfar;
    }

    return 0;
}

void kernel_memmanage(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    uint32_t address = fault_address(cfsr);
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, address, fault_pc(frame), 1))
    {
        scb_hw->cfsr = 0xffu;
        return;
    }

    panic("kernel memory fault CFSR=%08lx PC=%08lx addr=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)cfsr, (unsigned long)fault_pc(frame), (unsigned long)address,
          (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

void kernel_usagefault(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, 0, fault_pc(frame), 2))
    {
        scb_hw->cfsr = cfsr & 0xffff0000u;
        return;
    }

    panic("kernel usage fault CFSR=%08lx PC=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)cfsr, (unsigned long)fault_pc(frame),
          (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

void kernel_hardfault(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    uint32_t address = fault_address(cfsr);
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, address, fault_pc(frame), 3))
    {
        return;
    }

    panic("kernel hard fault HFSR=%08lx CFSR=%08lx PC=%08lx addr=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)scb_hw->hfsr, (unsigned long)cfsr, (unsigned long)fault_pc(frame),
          (unsigned long)address, (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

__attribute__((naked)) void isr_memmanage(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_memmanage");
}

__attribute__((naked)) void isr_usagefault(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_usagefault");
}

__attribute__((naked)) void isr_hardfault(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_hardfault");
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

static void fpu_init(void)
{
    scb_hw->cpacr |= M33_CPACR_CP10_BITS | M33_CPACR_CP11_BITS;
    volatile uint32_t *fpccr = (volatile uint32_t *)(PPB_BASE + M33_FPCCR_OFFSET);
    // PendSV restores FP registers itself; deferred saving could fault there.
    *fpccr = (*fpccr & ~(M33_FPCCR_LSPEN_BITS | M33_FPCCR_LSPACT_BITS)) | M33_FPCCR_ASPEN_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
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
    exception_set_priority(SVCALL_EXCEPTION, PICO_DEFAULT_IRQ_PRIORITY);
    scb_hw->shcsr |= M33_SHCSR_MEMFAULTENA_BITS | M33_SHCSR_USGFAULTENA_BITS;
    scb_hw->ccr |= M33_CCR_DIV_0_TRP_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
    fpu_init();
    mpu_init();
    if (!flash_safe_execute_core_init())
    {
        panic("core %u: flash lockout could not start", arch_core());
    }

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
    spin_lock_claim(PICO_SPINLOCK_ID_OS2);

    // The pico-sdk wakes core 1 and has it call start_this_core() on a stack
    // of its own, which its interrupt handlers then keep using.
    multicore_launch_core1(start_this_core);

    start_this_core();
}
