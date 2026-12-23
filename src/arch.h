// Boundary between the portable kernel (kernel.c) and the CPU-specific code
// (arch_cortex_m.c and switch_cortex_m33.S). Included
// from C and assembly.

#ifndef ARCH_H
#define ARCH_H

// Where the context switch finds the two fields it needs in struct thread.
// kernel.c checks these against the real struct layout at compile time.
#ifndef ARCH_THREAD_SP_OFFSET
#define ARCH_THREAD_SP_OFFSET 0
#endif
#ifndef ARCH_THREAD_STACK_LIMIT_OFFSET
#define ARCH_THREAD_STACK_LIMIT_OFFSET 4
#endif
#ifndef ARCH_THREAD_STATE_OFFSET
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
#define ARCH_THREAD_STATE_OFFSET 24
#else
#define ARCH_THREAD_STATE_OFFSET 12
#endif
#endif
#define ARCH_PROCESS_UNUSED 0
#define ARCH_PROCESS_EXITING 4

#ifndef __ASSEMBLER__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct thread;
struct cpu_info;

enum kernel_syscall
{
    KERNEL_SYSCALL_CREATE,
    KERNEL_SYSCALL_EXIT,
    KERNEL_SYSCALL_KILL,
    KERNEL_SYSCALL_CANCEL,
    KERNEL_SYSCALL_CANCELLED,
    KERNEL_SYSCALL_CANCEL_REQUESTED,
    KERNEL_SYSCALL_EXISTS,
    KERNEL_SYSCALL_CURRENT_ID,
    KERNEL_SYSCALL_IS_IDLE,
    KERNEL_SYSCALL_YIELD,
    KERNEL_SYSCALL_SLEEP,
    KERNEL_SYSCALL_MUTEX_LOCK,
    KERNEL_SYSCALL_MUTEX_LOCK_CANCELABLE,
    KERNEL_SYSCALL_MUTEX_UNLOCK,
    KERNEL_SYSCALL_SEMAPHORE_WAIT,
    KERNEL_SYSCALL_SEMAPHORE_WAIT_CANCELABLE,
    KERNEL_SYSCALL_SEMAPHORE_TRY_WAIT,
    KERNEL_SYSCALL_SEMAPHORE_SIGNAL,
    KERNEL_SYSCALL_PROCESS_INFO,
    KERNEL_SYSCALL_MALLOC,
    KERNEL_SYSCALL_FREE,
    KERNEL_SYSCALL_HEAP_INFO,
    KERNEL_SYSCALL_CPU_INFO,
    KERNEL_SYSCALL_MESSAGE_TEXT,
    KERNEL_SYSCALL_MESSAGE_READ,
    KERNEL_SYSCALL_TICKS,
    KERNEL_SYSCALL_IDLE_TICKS,
    KERNEL_SYSCALL_LOAD_INFO,
    KERNEL_SYSCALL_STARTED,
    KERNEL_SYSCALL_SHARED_MEMORY,
    KERNEL_SYSCALL_CONSOLE_WRITE,
    KERNEL_SYSCALL_USBBOOT,
    KERNEL_SYSCALL_MUTEX_TRY_LOCK,
    KERNEL_SYSCALL_SERVICE,
    KERNEL_SYSCALL_SHARED_REGISTER,
    KERNEL_SYSCALL_SHARED_PUBLISH,
    KERNEL_SYSCALL_SHARED_READ,
    KERNEL_SYSCALL_SHARED_SNAPSHOT,
    KERNEL_SYSCALL_SHARED_COUNT,
    KERNEL_SYSCALL_SHARED_INFO,
    KERNEL_SYSCALL_STORAGE_GET,
    KERNEL_SYSCALL_STORAGE_SET,
    KERNEL_SYSCALL_THREAD_CURRENT_ID,
    KERNEL_SYSCALL_THREAD_SPAWN,
};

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

// Kernel/exception execution is privileged; process Thread mode is not.
bool arch_privileged(void);
void arch_set_privilege(bool privileged);
void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size);
bool arch_flash_contains(uintptr_t address, size_t size);
void arch_usbboot(void) __attribute__((noreturn));
uintptr_t arch_syscall(enum kernel_syscall number, uintptr_t a, uintptr_t b, uintptr_t c);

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

// Kernel/exception stack for one core. Only the calling core's current usage is available.
void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used);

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
uint32_t arch_heap_lock(void);
void arch_heap_unlock(uint32_t previous);

// ---- Provided by the kernel, called by the arch layer ----

// The thread each core is running, indexed by core number. NULL until that
// core's first switch. The context switch reads this directly.
extern struct thread *kernel_current[];

// Choose the thread the calling core runs next, make it that core's
// kernel_current, and return it.
struct thread *kernel_pick_next(void);

// Advance time by one tick: wake sleepers and end the current time slice.
void kernel_tick(void);

// SVC entry: frame contains r0-r3 from Thread mode; r0 is the syscall number.
void kernel_svcall(uintptr_t *frame);
bool kernel_process_fault(void);
bool kernel_process_fault_details(uint32_t cfsr, uint32_t address, uint32_t pc, unsigned kind);

#endif // __ASSEMBLER__

#endif
