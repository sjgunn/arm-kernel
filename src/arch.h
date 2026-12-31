// Boundary between the portable kernel (kernel.c) and the CPU-specific code
// (arch_cortex_m.c and switch_cortex_m33.S). Included
// from C and assembly.

#ifndef ARCH_H
#define ARCH_H // Include guard.

// Where the context switch finds the two fields it needs in struct thread.
// kernel.c checks these against the real struct layout at compile time.
#ifndef ARCH_THREAD_SP_OFFSET
#define ARCH_THREAD_SP_OFFSET 0 // Arch thread sp offset.
#endif
#ifndef ARCH_THREAD_STACK_LIMIT_OFFSET
#define ARCH_THREAD_STACK_LIMIT_OFFSET 4 // Arch thread stack limit offset.
#endif
#ifndef ARCH_THREAD_STATE_OFFSET
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
#define ARCH_THREAD_STATE_OFFSET 24 // Arch thread state offset.
#else
#define ARCH_THREAD_STATE_OFFSET 12 // Arch thread state offset.
#endif
#endif
#define ARCH_PROCESS_UNUSED 0 // Arch process unused.
#define ARCH_PROCESS_EXITING 4 // Arch process exiting.

#ifndef __ASSEMBLER__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct thread;
struct cpu_info;
struct kernel_pio_config;

/**
 * @brief Kernel syscall data and state.
 */
enum kernel_syscall
{
    KERNEL_SYSCALL_CREATE, // System call for create.
    KERNEL_SYSCALL_EXIT, // System call for exit.
    KERNEL_SYSCALL_KILL, // System call for kill.
    KERNEL_SYSCALL_CANCEL, // System call for cancel.
    KERNEL_SYSCALL_CANCELLED, // System call for cancelled.
    KERNEL_SYSCALL_CANCEL_REQUESTED, // System call for cancel requested.
    KERNEL_SYSCALL_EXISTS, // System call for exists.
    KERNEL_SYSCALL_CURRENT_ID, // System call for current id.
    KERNEL_SYSCALL_IS_IDLE, // System call for is idle.
    KERNEL_SYSCALL_YIELD, // System call for yield.
    KERNEL_SYSCALL_SLEEP, // System call for sleep.
    KERNEL_SYSCALL_MUTEX_LOCK, // System call for mutex lock.
    KERNEL_SYSCALL_MUTEX_LOCK_CANCELABLE, // System call for mutex lock cancelable.
    KERNEL_SYSCALL_MUTEX_UNLOCK, // System call for mutex unlock.
    KERNEL_SYSCALL_SEMAPHORE_WAIT, // System call for semaphore wait.
    KERNEL_SYSCALL_SEMAPHORE_WAIT_CANCELABLE, // System call for semaphore wait cancelable.
    KERNEL_SYSCALL_SEMAPHORE_TRY_WAIT, // System call for semaphore try wait.
    KERNEL_SYSCALL_SEMAPHORE_SIGNAL, // System call for semaphore signal.
    KERNEL_SYSCALL_PROCESS_INFO, // System call for process info.
    KERNEL_SYSCALL_MALLOC, // System call for malloc.
    KERNEL_SYSCALL_FREE, // System call for free.
    KERNEL_SYSCALL_HEAP_INFO, // System call for heap info.
    KERNEL_SYSCALL_CPU_INFO, // System call for cpu info.
    KERNEL_SYSCALL_MESSAGE_TEXT, // System call for message text.
    KERNEL_SYSCALL_MESSAGE_READ, // System call for message read.
    KERNEL_SYSCALL_TICKS, // System call for ticks.
    KERNEL_SYSCALL_LOAD_INFO, // System call for load info.
    KERNEL_SYSCALL_STARTED, // System call for started.
    KERNEL_SYSCALL_SHARED_MEMORY, // System call for shared memory.
    KERNEL_SYSCALL_CONSOLE_WRITE, // System call for console write.
    KERNEL_SYSCALL_USBBOOT, // System call for usbboot.
    KERNEL_SYSCALL_MUTEX_TRY_LOCK, // System call for mutex try lock.
    KERNEL_SYSCALL_SERVICE, // System call for service.
    KERNEL_SYSCALL_SHARED_REGISTER, // System call for shared register.
    KERNEL_SYSCALL_SHARED_PUBLISH, // System call for shared publish.
    KERNEL_SYSCALL_SHARED_READ, // System call for shared read.
    KERNEL_SYSCALL_VFS, // System call for shared read.
    KERNEL_SYSCALL_SHARED_SNAPSHOT, // System call for shared snapshot.
    KERNEL_SYSCALL_SHARED_COUNT, // System call for shared count.
    KERNEL_SYSCALL_SHARED_INFO, // System call for shared info.
    KERNEL_SYSCALL_STORAGE_GET, // System call for storage get.
    KERNEL_SYSCALL_STORAGE_SET, // System call for storage set.
    KERNEL_SYSCALL_THREAD_CURRENT_ID, // System call for thread current id.
    KERNEL_SYSCALL_THREAD_SPAWN, // System call for thread spawn.
    KERNEL_SYSCALL_ALARM_CREATE, // System call for alarm create.
    KERNEL_SYSCALL_ALARM_WAIT, // System call for alarm wait.
    KERNEL_SYSCALL_ALARM_CANCEL, // System call for alarm cancel.
    KERNEL_SYSCALL_PIO_OPEN, // Claim and start a process-owned PIO state machine.
    KERNEL_SYSCALL_PIO_READ, // Read a process-owned PIO FIFO.
    KERNEL_SYSCALL_PIO_CLOSE, // Release a process-owned PIO state machine.
    KERNEL_SYSCALL_SPI_INIT, // Initialize an SPI bus at a requested baud rate.
    KERNEL_SYSCALL_SPI_DEINIT, // Disable and reset an SPI bus.
    KERNEL_SYSCALL_SPI_SET_BAUDRATE, // Set an initialized SPI bus baud rate.
    KERNEL_SYSCALL_SPI_GET_BAUDRATE, // Read an initialized SPI bus baud rate.
    KERNEL_SYSCALL_I2C_INIT, // Initialize an I2C bus at a requested baud rate.
    KERNEL_SYSCALL_GPIO_IRQ_OPEN, // Claim a GPIO edge interrupt for the calling process.
    KERNEL_SYSCALL_GPIO_IRQ_WAIT, // Wait for a GPIO edge interrupt or timeout.
    KERNEL_SYSCALL_GPIO_IRQ_CLOSE, // Release a process-owned GPIO edge interrupt.
    KERNEL_SYSCALL_SHARED_LOOKUP, // Resolve a key to a stable shared view.
    KERNEL_SYSCALL_BUS_LOCK, // Acquire a kernel-owned peripheral mutex.
    KERNEL_SYSCALL_BUS_TRY_LOCK, // Try to acquire a kernel-owned peripheral mutex.
    KERNEL_SYSCALL_BUS_UNLOCK, // Release a kernel-owned peripheral mutex.
    KERNEL_SYSCALL_PROCESS_EXIT_REASON, // Read a recorded process outcome.
    KERNEL_SYSCALL_PROCESS_EXIT_CODE, // Record a nonzero app entry result.
    KERNEL_SYSCALL_SHARED_REGION_CLAIM,
    KERNEL_SYSCALL_SHARED_REGION_LOOKUP,
    KERNEL_SYSCALL_SHARED_REGION_RELEASE,
    KERNEL_SYSCALL_SPI_DMA_OPEN,
    KERNEL_SYSCALL_SPI_DMA_WRITE,
    KERNEL_SYSCALL_SPI_DMA_CLOSE,
    KERNEL_SYSCALL_GPIO_PULLS,
    KERNEL_SYSCALL_GPIO_CONFIG,
};

/**
 * @brief Initialize a stack frame for a new execution context.
 * @param stack_top Top of the initial stack.
 * @param entry Entry function.
 * @param arg Entry argument.
 * @returns Saved stack pointer for the initial context switch.
 */
void *arch_init_stack(void *stack_top, void (*entry)(void *), void *arg);

/**
 * @brief Check whether a saved stack pointer is below its limit.
 * @param sp Sp supplied by the caller.
 * @param stack_limit Stack limit supplied by the caller.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_sp_is_below(const void *sp, const void *stack_limit);

/**
 * @brief Request PendSV on the calling core.
 * @returns None.
 */
void arch_pend_switch(void);

/**
 * @brief Return whether execution is privileged or in an exception.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_privileged(void);

/**
 * @brief Set Thread-mode privilege for the incoming scheduler context.
 * @param privileged Privileged supplied by the caller.
 * @returns None.
 */
void arch_set_privilege(bool privileged);

/**
 * @brief Program the process stack and heap MPU regions on this core.
 * @param stack Stack base address.
 * @param stack_size Stack size in bytes.
 * @param heap Heap base address or heap snapshot.
 * @param heap_size Heap size in bytes.
 * @returns None.
 */
void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size);
bool arch_gpio_pulls(unsigned pin, bool up, bool down);
bool arch_gpio_config(unsigned pin, unsigned function, bool init);

/**
 * @brief Check whether an address range is wholly within executable flash.
 * @param address Fault address when available.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_flash_contains(uintptr_t address, size_t size);

/**
 * @brief Reset into BOOTSEL USB drive mode.
 * @returns None.
 */
void arch_usbboot(void) __attribute__((noreturn));

/**
 * @brief Schedule a Pico SDK hardware alarm and pass its token to the callback.
 * @param period_ms Repeating period in milliseconds.
 * @param token Unique token passed to the hardware callback.
 * @returns Hardware alarm ID, or a negative value if unavailable.
 */
int32_t arch_alarm_schedule(uint32_t period_ms, uint32_t token);

/**
 * @brief Cancel a Pico SDK alarm if it was successfully scheduled.
 * @param id Object or scheduler identifier.
 * @returns None.
 */
void arch_alarm_cancel(int32_t id);

/**
 * @brief Claim and start a PIO state machine using the Pico SDK.
 * @param config Flash-resident program and state-machine configuration.
 * @returns One-based handle (PIO block * KERNEL_PIO_STATE_MACHINES + state machine + 1), or zero when unavailable.
 */
uint32_t arch_pio_open(const struct kernel_pio_config *config);

/**
 * @brief Read a PIO FIFO word without blocking.
 * @param handle Hardware handle.
 * @param value Destination for the FIFO word.
 * @returns True when a word was read, false if empty or invalid.
 */
bool arch_pio_read(uint32_t handle, uint32_t *value);

/**
 * @brief Stop and release a PIO state machine and its program.
 * @param handle Hardware handle.
 * @returns True when released, false if invalid or already closed.
 */
bool arch_pio_close(uint32_t handle);

/**
 * @brief Initialize an SPI bus or change its baud without resetting an initialized bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t arch_spi_init(unsigned bus, uint32_t baudrate);

/**
 * @brief Disable and reset an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns True when deinitialized, false if invalid or not initialized.
 */
bool arch_spi_deinit(unsigned bus);

/**
 * @brief Set the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t arch_spi_set_baudrate(unsigned bus, uint32_t baudrate);

/**
 * @brief Get the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t arch_spi_get_baudrate(unsigned bus);

bool arch_spi_dma_open(unsigned bus);
bool arch_spi_dma_start(unsigned bus, const uint16_t *data, size_t pixels);
void arch_spi_dma_close(unsigned bus);

/**
 * @brief Initialize an I2C bus, or change its baud without resetting an initialized bus.
 * @param bus I2C bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t arch_i2c_init(unsigned bus, uint32_t baudrate);

/**
 * @brief Enable a GPIO edge interrupt on core zero.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns True when enabled.
 */
bool arch_gpio_irq_open(unsigned pin, uint32_t events);

/**
 * @brief Disable a GPIO edge interrupt on core zero.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns None.
 */
void arch_gpio_irq_close(unsigned pin, uint32_t events);

/**
 * @brief Signal a GPIO edge event from the privileged interrupt handler.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns None.
 */
void kernel_gpio_irq_fired(unsigned pin, uint32_t events);

/**
 * @brief Issue SVC and return the value written by the kernel.
 * @param number Number supplied by the caller.
 * @param a A supplied by the caller.
 * @param b B supplied by the caller.
 * @param c C supplied by the caller.
 * @returns Value written to r0 by the SVC handler.
 */
uintptr_t arch_syscall(enum kernel_syscall number, uintptr_t a, uintptr_t b, uintptr_t c);

/**
 * @brief Initialize each core and start the second core and scheduler.
 * @returns None.
 */
void arch_start(void) __attribute__((noreturn));

/**
 * @brief Provide the architecture operation for core.
 * @returns Result of the operation.
 */
unsigned arch_core(void);

/**
 * @brief Fill processor, board, serial and memory information.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void arch_cpu_info(struct cpu_info *info);

/**
 * @brief Return the SDK heap capacity in bytes.
 * @returns Available SDK heap bytes.
 */
uint32_t arch_heap_size(void);

/**
 * @brief Read kernel stack size and current-core usage.
 * @param core Core number.
 * @param size Size in bytes.
 * @param used Used supplied by the caller.
 * @returns None.
 */
void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used);

/**
 * @brief Read the free-running microsecond counter.
 * @returns Wrapping microsecond timestamp.
 */
uint32_t arch_micros(void);

/**
 * @brief Stop the calling core until an interrupt or event arrives.
 * @returns None.
 */
void arch_idle(void);

/**
 * @brief Send an event to wake idle cores.
 * @returns None.
 */
void arch_wake_cores(void);

/**
 * @brief Take the scheduler spinlock and save the current interrupt state.
 * @returns Saved interrupt state to pass to arch_unlock.
 */
uint32_t arch_lock(void);

/**
 * @brief Release the scheduler spinlock and restore interrupts.
 * @param previous Previously saved interrupt state.
 * @returns None.
 */
void arch_unlock(uint32_t previous);

/**
 * @brief Take the allocator spinlock and save the current interrupt state.
 * @returns Saved interrupt state to pass to arch_heap_unlock.
 */
uint32_t arch_heap_lock(void);

/**
 * @brief Release the allocator spinlock and restore interrupts.
 * @param previous Previously saved interrupt state.
 * @returns None.
 */
void arch_heap_unlock(uint32_t previous);

/**
 * @brief Release the outgoing thread and choose the next ready thread on this core.
 * @returns Result of the operation.
 */
struct thread *kernel_pick_next(void);

/**
 * @brief Advance core-zero time, wake sleeping threads, and request a context switch.
 * @returns None.
 */
void kernel_tick(void);

/**
 * @brief Signal the matching process alarm and return its next hardware deadline.
 * @param token Unique token passed to the hardware callback.
 * @returns Negative microsecond delay to repeat, or zero to stop.
 */
int64_t kernel_alarm_fired(uint32_t token);

/**
 * @brief Dispatch a system call from the interrupted register frame.
 * @param frame Frame supplied by the caller.
 * @returns None.
 */
void kernel_svcall(uintptr_t *frame);

/**
 * @brief Terminate a process after an explicit kernel-detected fault.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_fault(void);

/**
 * @brief Classify, log, and terminate a process fault without stopping the kernel.
 * @param cfsr Configurable Fault Status Register value.
 * @param address Fault address when available.
 * @param pc Faulting program counter.
 * @param kind Fault category.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_fault_details(uint32_t cfsr, uint32_t address, uint32_t pc, unsigned kind);

extern struct thread *kernel_current[]; // Kernel current.

#endif // __ASSEMBLER__

#endif
