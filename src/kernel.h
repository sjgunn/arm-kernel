// Public API of the kernel: what application code is allowed to call.

#ifndef KERNEL_H
#define KERNEL_H // Include guard.

#include <stdbool.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "shared.h"

#ifdef PICO_ON_DEVICE
#include "hardware/platform_defs.h"
#endif

#define KERNEL_CORES 2          // RP2350 has two processor cores
#define KERNEL_MAX_PROCESSES 32 // Scheduler slots shared by processes and nested threads.
#define KERNEL_STACK_SIZE 2048  // bytes of stack a process's initial thread gets unless it asks for a different size; a multiple of 8
#define KERNEL_TICK_MS 1        // time between timer interrupts
#ifndef KERNEL_ARENA_SIZE
#define KERNEL_ARENA_SIZE 8192 // RAM allocated per process; must be a multiple of 32
#endif
#define KERNEL_ARENA_GUARD 32                                         // Guard bytes below an aligned process stack.
#define KERNEL_SHARED_REGION_OFFSET 16384                             // Named framebuffer follows the original fixed shared RAM.
#define KERNEL_SHARED_SIZE (KERNEL_SHARED_REGION_OFFSET + SHARED_REGION_SIZE)
#define KERNEL_SHARED_RESERVED_SIZE 14336                             // console/process state; public shared RAM starts after this
#define KERNEL_MAX_HEAP_BLOCKS 256                                    // Maximum private heap block descriptors.
#define KERNEL_PROCESS_NAME_SIZE 32                                   // Maximum copied process name size.
#define KERNEL_SERIAL_SIZE 33                                         // Serial string capacity including terminator.
#define KERNEL_MAX_PROCESS_INFO (KERNEL_MAX_PROCESSES + KERNEL_CORES) // Maximum snapshot entries including idle threads.
#define KERNEL_MESSAGE_CATEGORY_SIZE 16                               // Maximum copied message category bytes.
#define KERNEL_MESSAGE_TEXT_SIZE 128                                  // Maximum copied message text bytes.
#define KERNEL_PIO_STATE_MACHINES 4                                   // State machines per RP2350 PIO block.
#define KERNEL_MAX_PIO (3 * KERNEL_PIO_STATE_MACHINES)                // Three RP2350 PIO blocks.
#define KERNEL_PWM_SLICES 12                                          // RP2350 PWM slices; each has two channels.
#define KERNEL_MAX_GPIO_IRQ 48                                       // Maximum RP2350 GPIO bank pins.
#define KERNEL_GPIO_IRQ_FALL 0x04u                                   // GPIO falling-edge event.
#define KERNEL_GPIO_IRQ_RISE 0x08u                                   // GPIO rising-edge event.

typedef void (*process_entry_t)(void *arg);

/**
 * @brief Shared peripheral resources that require transaction/configuration coordination.
 */
enum kernel_bus
{
    KERNEL_BUS_I2C, // I2C controller index 0 or 1.
    KERNEL_BUS_SPI, // SPI controller index 0 or 1.
    KERNEL_BUS_PWM, // PWM slice index 0 through 11.
};

/**
 * @brief Flash-resident PIO program and state-machine configuration.
 */
struct kernel_pio_config
{
    const uint16_t *instructions; // Pointer to immutable, flash-resident PIO instructions.
    uint8_t length;               // Number of instructions.
    int8_t origin;                // Instruction origin, or -1 for automatic placement.
    uint8_t set_pin;              // GPIO used by SET PINS.
    uint8_t in_pin;               // GPIO used by IN PINS and WAIT PIN.
    uint8_t push_threshold;       // Number of bits before FIFO push.
    uint8_t initial_x;            // Initial X register value (0-31).
    bool shift_right;             // Shift input data to the right when true.
    bool autopush;                // Automatically push when the input shift threshold is reached.
    uint16_t clock_div;           // Integer system-clock divider.
};

/**
 * @brief Return the configured system clock without a syscall.
 * @returns Clock frequency in Hz, or zero when SDK clock configuration is unavailable.
 */
static inline uint32_t kernel_clock_hz(void)
{
#ifdef SYS_CLK_HZ
    return SYS_CLK_HZ;
#else
    return 0;
#endif
}

/**
 * @brief Scheduler states for process and nested-thread execution contexts.
 */
typedef enum process_state
{
    PROCESS_UNUSED,   // Slot is free or the thread has ended.
    PROCESS_READY,    // Runnable and waiting for a core.
    PROCESS_SLEEPING, // Waiting for a scheduler tick deadline.
    PROCESS_BLOCKED,  // Waiting for a synchronization object.
    PROCESS_EXITING,  // Terminated but still leaving its core.
} process_state_t;

/**
 * @brief Recorded outcome of a process owner.
 */
enum process_exit_reason
{
    PROCESS_EXIT_UNKNOWN, // No recorded outcome.
    PROCESS_EXIT_NORMAL, // Entry returned successfully.
    PROCESS_EXIT_CRASHED, // Fault or nonzero entry result.
    PROCESS_EXIT_CANCELLED, // Graceful cancellation.
    PROCESS_EXIT_KILLED, // Forced termination.
};

/**
 * @brief Kernel ticks and per-core idle measurements.
 */
struct kernel_load
{
    uint32_t ticks;                 // Core-zero scheduler ticks since startup.
    uint64_t idle_us[KERNEL_CORES]; // measured idle time per core
};

/**
 * @brief Public scheduler snapshot for a process or nested thread.
 */
struct process_info
{
    uint32_t id;                                 // unique to this thread: a later thread never gets the same one
    uint32_t process_id;                         // owning process; equal to id for its initial thread
    uint32_t parent_id;                          // thread that spawned it; zero for initial threads and idle threads
    const char *name;                            // Name copied or referenced by this object.
    char name_storage[KERNEL_PROCESS_NAME_SIZE]; // NUL-terminated copy of the scheduler name.
    process_state_t state;                       // Current scheduler state.
    bool running;                                // a core is running it right now
    bool idle;                                   // one of the cores' idle threads, outside the application thread slots
    bool cancel_requested;                       // Whether graceful cancellation was requested.
    int core;                                    // the core it is on, or was last on; -1 if it has not run yet
    uint64_t cpu_us;                             // processor time it has used so far, in microseconds
    uint64_t cpu_us_core[KERNEL_CORES];          // processor time attributed to each core
    uint64_t cpu_wait_us;                        // total time ready but not running; zero for idle threads
    uint64_t age_us;                             // time since creation, including sleeping and blocked time
    uint32_t stack_size;                         // bytes of stack it was given
    uint32_t stack_peak;                         // the most of that it has ever used; equal to stack_size means it overflowed
    uint32_t heap_bytes;                         // memory it holds from kernel_malloc()
};

typedef struct process_info process_info_t;
struct kernel_mutex;

/**
 * @brief Scheduler execution context, stack, process ownership, and accounting.
 */
struct thread
{
    void *sp;                                    // saved stack pointer; NULL marks an invalid outgoing stack
    void *stack_limit;                           // lowest address of its stack; NULL if the slot has no stack
    size_t stack_size;                           // how many bytes of stack there are above that
    process_state_t state;                       // Current scheduler state.
    uint32_t wake_tick;                          // when a sleeping thread becomes ready again
    const void *waiting_for;                     // the mutex or semaphore a blocked thread is waiting for
    bool on_core;                                // Whether a core currently owns or is still saving this thread.
    bool heap_operation;                         // Whether this thread is inside an allocator operation.
    bool cancel_pending;                         // Whether forced cancellation must wait for heap cleanup.
    bool cancel_requested;                       // Whether graceful cancellation was requested.
    bool ready_waiting;                          // ready_since is running; false while on a core or blocked/sleeping
    bool privileged;                             // only kernel idle threads run privileged in Thread mode
    bool arena_owned;                            // Whether this process owns an arena allocation.
    uint8_t *arena;                              // Aligned process arena base.
    void *arena_allocation;                      // Original allocation pointer for arena reclamation.
    uint8_t *heap_start;                         // Start of the private process heap.
    size_t heap_size;                            // Private heap capacity in bytes.
    size_t heap_cursor;                          // Next unallocated offset in the private heap.
    struct kernel_mutex *mutexes;                // Mutex ownership chain for cleanup.
    const char *name;                            // Name copied or referenced by this object.
    char name_storage[KERNEL_PROCESS_NAME_SIZE]; // NUL-terminated copy of the scheduler name.
    uint32_t id;                                 // unique to this thread
    int last_core;                               // the core that chose it most recently, or -1
    uint32_t run_start;                          // when that core chose it, in microseconds
    uint64_t cpu_us;                             // processor time used in all its earlier turns
    uint64_t cpu_us_core[KERNEL_CORES];          // Processor time accumulated for each core.
    uint64_t cpu_wait_us;                        // time spent ready but not on a core
    uint64_t created_tick;                       // uptime_ticks when this thread was created
    uint32_t ready_since;                        // arch_micros() when it last became ready and not on a core
    uint32_t heap_bytes;                         // memory it holds from kernel_malloc()
    void *storage;                               // process-owned state retained across repeated invocations
    uint32_t process_id;                         // owner process ID; equal to id for the initial thread
    uint32_t parent_id;                          // thread that spawned it; zero for initial threads and idle threads
    bool process_owner;                          // Whether this thread is the process initial thread.
    bool wait_timed;                             // Whether a blocked wait has a scheduler deadline.
    bool wait_expired;                           // Whether the latest timed wait reached its deadline.
    bool irq_queued;                             // Whether this thread is queued for IRQ-priority scheduling.
    void *thread_stack_allocation;               // Original allocation pointer for a nested thread stack.
};

/**
 * @brief Counted semaphore for thread or interrupt signaling.
 */
struct kernel_semaphore
{
    uint32_t count; // signals not yet taken
};

/**
 * @brief Processor, board, memory, and reset information.
 */
struct cpu_info
{
    const char *chip;                        // RP2350
    const char *core;                        // Cortex-M33
    const char *board;                       // the board the firmware was built for, for example "pico2"
    const char *serial;                      // this board's own unique number, as hex digits
    char serial_storage[KERNEL_SERIAL_SIZE]; // Serial storage.
    const char *architecture;                // ARMv8-M Mainline
    uint32_t clock_hz;                       // system clock frequency
    unsigned cores;                          // processor cores running threads
    bool fpu;                                // hardware floating point
    unsigned mpu_regions;                    // MPU regions per core
    uint32_t ram_bytes;                      // SRAM, including the 8 KiB of scratch RAM
    uint32_t static_ram_bytes;               // fixed RAM from the start of SRAM through __end__, including dmesg
    uint32_t scratch_ram_bytes;              // the separate scratch RAM not used by the heap
    uint32_t flash_bytes;                    // flash capacity configured for the board
    uint32_t firmware_bytes;                 // size of the image in flash
    uint32_t reset_reason;                   // raw watchdog REASON register at boot
    uint32_t watchdog_scratch[8];            // raw watchdog scratch registers at boot; 4-7 are reserved by the SDK
};

/**
 * @brief Arena, heap, and kernel-stack memory accounting.
 */
struct heap_info
{
    uint32_t size;               // maximum arena capacity, not reserved at boot
    uint32_t used;               // in use: what threads hold from kernel_malloc(), plus thread stacks
    uint32_t stacks;             // how much of `used` is thread stacks
    uint32_t thread_stack_bytes; // nested thread stacks allocated outside process arenas
    uint32_t peak;               // the highest `used` has ever been
    uint32_t dmesg_bytes;        // fixed RAM reserved for the message ring, not part of `used`
    uint32_t arena_size;         // allocated RAM per process, including guard, stack and heap
    uint32_t arena_bytes;        // arenas currently allocated from the kernel heap
    uint32_t shared_size;        // fixed shared RAM mapped into every process
    uint32_t kernel_stack_size;  // combined kernel/exception stacks for both cores
    uint32_t kernel_stack_peak;  // combined observed high-water marks
};

/**
 * @brief Kernel message severity levels.
 */
enum severity
{
    SEVERITY_NORMAL,   // Message severity: normal.
    SEVERITY_WARNING,  // Message severity: warning.
    SEVERITY_ERROR,    // Message severity: error.
    SEVERITY_CRITICAL, // Message severity: critical.
};

/**
 * @brief Decoded kernel message returned by dmesg.
 */
struct message_info
{
    uint32_t tick;                               // when it was written: what kernel_ticks() was then
    enum severity severity;                      // Message severity level.
    char category[KERNEL_MESSAGE_CATEGORY_SIZE]; // Category.
    char text[KERNEL_MESSAGE_TEXT_SIZE];         // Text.
};

/**
 * @brief Return the display name of a scheduler state.
 * @param thread Process snapshot to inspect.
 * @returns Static state name.
 */
static inline const char *process_state_name(const struct process_info *thread)
{
    if (thread->state == PROCESS_EXITING)
    {
        return "exiting";
    }

    if (thread->cancel_requested)
    {
        return "cancel";
    }

    if (thread->running)
    {
        return "running";
    }

    switch (thread->state)
    {
    case PROCESS_READY:
        return "ready";

    case PROCESS_SLEEPING:
        return "sleeping";

    case PROCESS_BLOCKED:
        return "blocked";

    case PROCESS_EXITING:
        return "exiting";

    default:
        return "?";
    }
}

/**
 * @brief Perform create for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create(const char *name, process_entry_t entry, void *arg);

/**
 * @brief Perform create sized for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create_sized(const char *name, process_entry_t entry, void *arg, size_t stack_size);

/**
 * @brief Perform create with heap for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @param heap_size Heap size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create_with_heap(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size);

/**
 * @brief Perform service create for the kernel.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t kernel_service_create(const char *name, process_entry_t entry, void *arg, size_t stack_size);

/**
 * @brief Perform exit for process management.
 * @returns None.
 */
void process_exit(void) __attribute__((noreturn));

/**
 * @brief Perform kill for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_kill(uint32_t id);

/**
 * @brief Perform cancel for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancel(uint32_t id);

/**
 * @brief Perform cancelled for process management.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancelled(void);

/**
 * @brief Perform cancel requested for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancel_requested(uint32_t id);

/**
 * @brief Thread current id.
 * @returns Result of the operation.
 */
uint32_t thread_current_id(void);

/**
 * @brief Thread spawn.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t thread_spawn(const char *name, process_entry_t entry, void *arg, size_t stack_size);

/**
 * @brief Perform storage for process management.
 * @returns Allocated or stored pointer, or NULL when unavailable.
 */
void *process_storage(void);

/**
 * @brief Perform set storage for process management.
 * @param storage Storage supplied by the caller.
 * @returns None.
 */
void process_set_storage(void *storage);

/**
 * @brief Perform exists for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_exists(uint32_t id);

/**
 * @brief Set the foreground process owner for fault visibility (privileged callers only).
 * @param id Foreground process owner ID, or zero when no process owns the console.
 * @returns None.
 */
void kernel_set_foreground_process(uint32_t id);

/**
 * @brief Return the recorded outcome of a process owner.
 * @param id Process owner ID.
 * @returns Recorded outcome, or PROCESS_EXIT_UNKNOWN when unavailable.
 */
enum process_exit_reason kernel_process_exit_reason(uint32_t id);

/**
 * @brief Record a nonzero app entry result as a process crash.
 * @param code App entry return code.
 * @returns None.
 */
void kernel_process_exit_code(int code);

/**
 * @brief Perform current id for process management.
 * @returns Result of the operation.
 */
uint32_t process_current_id(void);

/**
 * @brief Perform is idle for the kernel.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_is_idle(uint32_t id);

/**
 * @brief Perform process service for the kernel.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_service(uint32_t id);

/**
 * @brief Initialize idle threads and start both processor cores.
 * @returns None.
 */
void kernel_start(void) __attribute__((noreturn));

/**
 * @brief Thread yield.
 * @returns None.
 */
void thread_yield(void);

/**
 * @brief Thread sleep.
 * @param ms Ms supplied by the caller.
 * @returns None.
 */
void thread_sleep(uint32_t ms);

/**
 * @brief Perform mutex lock for the kernel.
 * @param m Mutex to operate on.
 * @returns None.
 */
void kernel_mutex_lock(struct kernel_mutex *m);

/**
 * @brief Perform mutex try lock for the kernel.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_mutex_try_lock(struct kernel_mutex *m);

/**
 * @brief Perform mutex lock cancelable for the kernel.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_mutex_lock_cancelable(struct kernel_mutex *m);

/**
 * @brief Perform mutex unlock for the kernel.
 * @param m Mutex to operate on.
 * @returns None.
 */
void kernel_mutex_unlock(struct kernel_mutex *m);

/**
 * @brief Acquire a kernel-owned peripheral mutex, cancelably.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns True when acquired, false on cancellation or invalid resource.
 */
bool kernel_bus_lock(enum kernel_bus bus, unsigned index);

/**
 * @brief Try to acquire a kernel-owned peripheral mutex without waiting.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns True when acquired, false when busy or invalid.
 */
bool kernel_bus_try_lock(enum kernel_bus bus, unsigned index);

/**
 * @brief Release a kernel-owned peripheral mutex held by the calling thread.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns True when released, false if invalid or not owned.
 */
bool kernel_bus_unlock(enum kernel_bus bus, unsigned index);

/**
 * @brief Perform semaphore wait for the kernel.
 * @param s Semaphore to operate on.
 * @returns None.
 */
void kernel_semaphore_wait(struct kernel_semaphore *s);

/**
 * @brief Perform semaphore wait cancelable for the kernel.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_semaphore_wait_cancelable(struct kernel_semaphore *s);

/**
 * @brief Perform semaphore try wait for the kernel.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_semaphore_try_wait(struct kernel_semaphore *s);

/**
 * @brief Perform semaphore signal for the kernel.
 * @param s Semaphore to operate on.
 * @returns None.
 */
void kernel_semaphore_signal(struct kernel_semaphore *s);

/**
 * @brief Perform process info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @param max Maximum entries to return.
 * @returns Number of entries or items.
 */
unsigned kernel_process_info(process_info_t *info, unsigned max);

/**
 * @brief Perform malloc for the kernel.
 * @param size Size in bytes.
 * @returns Allocated or stored pointer, or NULL when unavailable.
 */
void *kernel_malloc(size_t size);

/**
 * @brief Perform free for the kernel.
 * @param memory Memory supplied by the caller.
 * @returns None.
 */
void kernel_free(void *memory);

/**
 * @brief Perform heap info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_heap_info(struct heap_info *info);

/**
 * @brief Perform shared memory for the kernel.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
void *kernel_shared_memory(size_t *size);

/**
 * @brief Perform shared region for the kernel.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
void *kernel_shared_region(size_t *size);
bool kernel_gpio_pulls(unsigned pin, bool up, bool down);
bool kernel_gpio_init(unsigned pin);
bool kernel_gpio_set_function(unsigned pin, unsigned function);

/**
 * @brief Perform console write for the kernel.
 * @param text NUL-terminated text.
 * @returns None.
 */
void kernel_console_write(const char *text);

/**
 * @brief Perform console drain for the kernel.
 * @returns None.
 */
void kernel_console_drain(void);

/**
 * @brief Perform usbboot for the kernel.
 * @returns None.
 */
void kernel_usbboot(void) __attribute__((noreturn));

/**
 * @brief Create a repeating hardware alarm owned by the calling process.
 * @param period_ms Repeating period in milliseconds.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t kernel_alarm_create(uint32_t period_ms);

/**
 * @brief Wait for an alarm signal or cancellation.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_alarm_wait(uint32_t id);

/**
 * @brief Cancel an alarm owned by the calling process.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_alarm_cancel(uint32_t id);

/**
 * @brief Claim a PIO state machine and start a flash-resident program.
 * @param config State-machine configuration owned by the caller.
 * @returns One-based handle (PIO block * KERNEL_PIO_STATE_MACHINES + state machine + 1), or zero when unavailable.
 */
uint32_t kernel_pio_open(const struct kernel_pio_config *config);

/**
 * @brief Read one FIFO word without blocking.
 * @param handle Process-owned PIO handle.
 * @param value Destination for the FIFO word.
 * @returns True when a word was read, false if empty or invalid.
 */
bool kernel_pio_read(uint32_t handle, uint32_t *value);

/**
 * @brief Stop and release a process-owned PIO state machine.
 * @param handle Process-owned PIO handle.
 * @returns True when released, false if invalid or already closed.
 */
bool kernel_pio_close(uint32_t handle);

/**
 * @brief Initialize an SPI bus, or change its baud without resetting an initialized bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t kernel_spi_init(unsigned bus, uint32_t baudrate);

/**
 * @brief Disable and reset an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns True when deinitialized, false if invalid or not initialized.
 */
bool kernel_spi_deinit(unsigned bus);

/**
 * @brief Set the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t kernel_spi_set_baudrate(unsigned bus, uint32_t baudrate);

/**
 * @brief Get the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t kernel_spi_get_baudrate(unsigned bus);

/** Claim a process-owned DMA channel for 16-bit SPI writes; returns bus + 1. */
uint32_t kernel_spi_dma_open(unsigned bus);
/** Send native RGB565 words through DMA and wait cancelably for completion. */
bool kernel_spi_dma_write(uint32_t handle, const uint16_t *data, size_t pixels);
/** Release a process-owned SPI DMA channel. */
bool kernel_spi_dma_close(uint32_t handle);
/** Signal DMA completion from the privileged IRQ handler. */
void kernel_spi_dma_fired(unsigned bus);

/**
 * @brief Initialize an I2C bus, or change its baud without resetting an initialized bus.
 * @param bus I2C bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t kernel_i2c_init(unsigned bus, uint32_t baudrate);

/**
 * @brief Claim a GPIO edge interrupt for the calling process.
 * @param pin GPIO number.
 * @param events KERNEL_GPIO_IRQ_FALL and/or KERNEL_GPIO_IRQ_RISE.
 * @returns One-based handle, or zero when invalid or already owned.
 */
uint32_t kernel_gpio_irq_open(unsigned pin, uint32_t events);

/**
 * @brief Wait for a GPIO edge event or a scheduler timeout.
 * @param handle Process-owned GPIO IRQ handle.
 * @param timeout_ms Maximum wait in milliseconds; zero checks without blocking.
 * @returns True on an event, false on timeout, cancellation or invalid handle.
 */
bool kernel_gpio_irq_wait(uint32_t handle, uint32_t timeout_ms);

/**
 * @brief Release a GPIO edge interrupt owned by the calling process.
 * @param handle Process-owned GPIO IRQ handle.
 * @returns True when released, false if invalid or not owned.
 */
bool kernel_gpio_irq_close(uint32_t handle);

/**
 * @brief Perform cpu info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_cpu_info(struct cpu_info *info);

/**
 * @brief Perform message for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void kernel_message(const char *category, enum severity severity, const char *format, ...) __attribute__((format(printf, 3, 4)));

/**
 * @brief Perform messagev for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param args Variable argument list.
 * @returns None.
 */
void kernel_messagev(const char *category, enum severity severity, const char *format, va_list args) __attribute__((format(printf, 3, 0)));

/**
 * @brief Perform message text for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param message NUL-terminated message.
 * @returns None.
 */
void kernel_message_text(const char *category, enum severity severity, const char *message);

/**
 * @brief Perform message read for the kernel.
 * @param position Cursor, byte, or message position.
 * @param info Destination for a snapshot or information structure.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_message_read(uint64_t *position, struct message_info *info);

/**
 * @brief Perform ticks for the kernel.
 * @returns Core-zero scheduler tick count.
 */
uint32_t kernel_ticks(void);

/**
 * @brief Perform load info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_load_info(struct kernel_load *info);

/**
 * @brief Perform started for the kernel.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_started(void);

#endif
