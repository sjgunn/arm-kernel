// Boundary between the portable kernel (kernel.c) and the CPU-specific code
// (arch_cortex_m.c and the switch_cortex_*.S for the CPU in use). Included
// from C and assembly.

#ifndef ARCH_H
#define ARCH_H

// Where the context switch finds the two fields it needs in struct thread.
// kernel.c checks these against the real struct layout at compile time.
#ifndef ARCH_THREAD_SP_OFFSET
#define ARCH_THREAD_SP_OFFSET          0
#endif
#ifndef ARCH_THREAD_STACK_LIMIT_OFFSET
#define ARCH_THREAD_STACK_LIMIT_OFFSET 4
#endif

#ifndef __ASSEMBLER__

#include <stdbool.h>
#include <stdint.h>

struct thread;
struct cpu_info;

// ---- Provided by the arch layer, called by the kernel ----

// Fill the top of a new thread's stack so that the first switch into it
// begins executing entry(arg). Returns the stack pointer to save for it.
void *arch_init_stack(void *stack_top, void (*entry)(void *), void *arg);

// True if a stack pointer saved by the context switch is below the lowest
// address of the stack it belongs to.
bool arch_sp_is_below(const void *sp, const void *stack_limit);

// Ask for a context switch. It happens as soon as no interrupt handler is
// running, which from thread code means immediately.
void arch_pend_switch(void);

// Start every core. Each one starts the timer interrupt that calls
// kernel_tick(), then performs its very first switch, into whichever thread
// the kernel picks for it.
void arch_start(void) __attribute__((noreturn));

// The number of the core this code is running on: 0 or 1.
unsigned arch_core(void);

// Fill in the chip, core type, board and clock frequency.
void arch_cpu_info(struct cpu_info *info);

// How many bytes of RAM are set aside for malloc() in total.
uint32_t arch_heap_size(void);

// A free-running count of microseconds. It wraps round after about 71
// minutes, so only differences between two readings are meaningful.
uint32_t arch_micros(void);

// Stop this core until one of its interrupts arrives or another core calls
// arch_wake_cores().
void arch_idle(void);

// Bring any idle core out of arch_idle(), because a thread has become ready.
void arch_wake_cores(void);

// Take and release the kernel lock, which guards all of the kernel's data.
// Taking it turns this core's interrupts off, so that the calling code is
// not switched out, and then waits for the other core to release the lock if
// it holds it. Releasing it puts interrupts back how they were. Keep the code
// in between short: the other core may be waiting.
uint32_t arch_lock(void);
void arch_unlock(uint32_t previous);

// ---- Provided by the kernel, called by the arch layer ----

// The thread each core is running, indexed by core number. NULL until that
// core's first switch. The context switch reads this directly.
extern struct thread *kernel_current[];

// Choose the thread the calling core runs next, make it that core's
// kernel_current, and return it.
struct thread *kernel_pick_next(void);

// Advance time by one tick: wake sleepers and end the current time slice.
void kernel_tick(void);

#endif // __ASSEMBLER__

#endif
