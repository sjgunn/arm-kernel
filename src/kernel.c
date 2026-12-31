// Portable half of the kernel: the thread table and the scheduling policy.
// Nothing in this file knows which CPU it is running on.

#include "kernel.h"

#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "arch.h"
#include "vfs/vfs.h"
#include "pico.h"

#define IDLE_STACK_SIZE 128                                                                                         // Dedicated stack size for each idle thread.
#define MIN_STACK_SIZE 128                                                                                          // Minimum requested thread stack size.
#define DMESG_RING_BUFFER_SIZE 32000                                                                                // Fixed size of the packed kernel message ring.
#define FAULT_CFSR_IACCVIOL (1u << 0)                                                                               // Fault cfsr iaccviol.
#define FAULT_CFSR_DACCVIOL (1u << 1)                                                                               // Fault cfsr daccviol.
#define FAULT_CFSR_MUNSTKERR (1u << 3)                                                                              // Fault cfsr munstkerr.
#define FAULT_CFSR_MSTKERR (1u << 4)                                                                                // Fault cfsr mstkerr.
#define FAULT_CFSR_MMARVALID (1u << 7)                                                                              // Fault cfsr mmarvalid.
#define FAULT_CFSR_STKOF (1u << 20)                                                                                 // Fault cfsr stkof.
#define FAULT_CFSR_DIVBYZERO (1u << 25)                                                                             // Fault cfsr divbyzero.
#define CALL(number, a, b, c) arch_syscall(KERNEL_SYSCALL_##number, (uintptr_t)(a), (uintptr_t)(b), (uintptr_t)(c)) // Issue a typed SVC through the architecture layer.
#define CONSOLE_INVALID (UINTPTR_MAX)                                                                               // Sentinel for invalid console output.
#define KERNEL_ALARMS 8                                                                                             // Maximum simultaneous process-owned hardware alarms.
#define STACK_FILL 0xa5                                                                                             // Byte written into unused stack memory.
#define STACK_GUARD_BYTES 16                                                                                        // Lowest stack bytes checked for overflow.

_Static_assert(offsetof(struct thread, sp) == ARCH_THREAD_SP_OFFSET, "struct thread layout must match arch.h");
_Static_assert(offsetof(struct thread, stack_limit) == ARCH_THREAD_STACK_LIMIT_OFFSET, "struct thread layout must match arch.h");
_Static_assert(offsetof(struct thread, state) == ARCH_THREAD_STATE_OFFSET, "thread state layout must match arch.h");
_Static_assert(PROCESS_UNUSED == ARCH_PROCESS_UNUSED && PROCESS_EXITING == ARCH_PROCESS_EXITING, "process termination states must match arch.h");
_Static_assert(KERNEL_STACK_SIZE % 8 == 0, "stack size must be a multiple of 8");
_Static_assert(KERNEL_ARENA_SIZE % 32 == 0 && KERNEL_ARENA_SIZE >= 256, "process arena must be at least 256 bytes and aligned to 32");
_Static_assert(KERNEL_SHARED_SIZE % 32 == 0 && KERNEL_SHARED_SIZE >= 32, "shared memory must be at least 32 bytes and aligned to 32");
_Static_assert(SHARED_VIEW_HEADER_SIZE + 7 <= SHARED_VALUE_HEADER_SIZE, "mapped shared views must fit within the dictionary pool");
_Static_assert(SHARED_POOL_SIZE >= SHARED_VALUE_HEADER_SIZE + 1, "shared pool must hold at least one value");

/**
 * @brief Process create args data and state.
 */
struct process_create_args
{
    const char *name;      // Name copied or referenced by this object.
    process_entry_t entry; // Function executed when the process or thread starts.
    void *arg;             // Opaque argument passed to the entry function.
    size_t stack_size;     // Stack size in bytes.
    size_t heap_size;      // Private heap capacity in bytes.
};

/**
 * @brief Thread spawn args data and state.
 */
struct thread_spawn_args
{
    const char *name;      // Name copied or referenced by this object.
    process_entry_t entry; // Function executed when the process or thread starts.
    void *arg;             // Opaque argument passed to the entry function.
    size_t stack_size;     // Stack size in bytes.
};

static struct thread *create_process(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size, uint32_t *id, bool service);
static void process_exit_impl(void);
static void kernel_message_text_impl(const char *category, enum severity severity, const char *message);
static size_t console_queue(const char *text, size_t size);
static void report_process_fault(const char *name, uint32_t id, uint32_t cfsr, uint32_t address, uint32_t pc, unsigned kind, const char *reason, bool visible);
static bool process_writable(const struct thread *t, uintptr_t address, size_t size);
static bool process_readable(const struct thread *t, uintptr_t address, size_t size);
static bool vfs_readable(const void *context, uintptr_t address, size_t size);
static bool vfs_writable(const void *context, uintptr_t address, size_t size);
static bool process_string(const struct thread *t, const char *text, size_t limit, bool writable);
static struct thread *process_owner(const struct thread *t);
static bool heap_free_block(struct thread *owner, void *memory);
static struct thread *self(void);
static unsigned syscall_semaphore_wait(struct kernel_semaphore *s, bool cancelable);
static void record_process_exit(uint32_t id, enum process_exit_reason reason);
static void release_shared_region_locked(void);

static struct thread threads[KERNEL_MAX_PROCESSES]; // Scheduler slots for process and nested-thread contexts.
static struct
{
    uint32_t id; // Process owner ID.
    enum process_exit_reason reason; // First recorded outcome.
} process_exits[64];
static unsigned process_exit_next;
static uint32_t foreground_process_id; // Foreground process owner for fault output routing.
static uint8_t shared_memory[KERNEL_SHARED_SIZE + SHARED_CACHE_REGION_SIZE] __attribute__((aligned(32)));
static uint8_t shared_pool[SHARED_POOL_SIZE] __attribute__((aligned(4)));
static size_t shared_pool_used;      // Bytes currently used by the packed shared pool.
static uint32_t shared_pool_count;   // Number of registered shared values.
static uint32_t shared_cache_offsets[256]; // Stable mapped cache offsets indexed by dictionary index.
static size_t shared_cache_used; // Bytes currently used by the mapped shared view cache.
static struct
{
    char name[SHARED_KEY_SIZE];
    uint32_t owner;
    uint32_t width;
    uint32_t height;
    uint32_t generation;
} region_state;
static uint8_t console_output[8192]; // Kernel queue for unprivileged console output.
static size_t console_head;          // Next queued console byte to drain.
static size_t console_tail;          // Next queued console byte to write.

/**
 * @brief Process-owned repeating hardware alarm and waiter semaphore.
 */
struct kernel_alarm
{
    uint32_t id;                    // Unique identifier for this object or scheduler entry.
    uint32_t owner;                 // Owning thread or process identifier.
    uint32_t period_ms;             // Repeating interval in milliseconds.
    int32_t hardware_id;            // SDK hardware alarm handle.
    struct kernel_semaphore signal; // Semaphore used to wake waiters.
};

static struct kernel_alarm alarms[KERNEL_ALARMS];                    // Process-owned repeating hardware alarm descriptors.
static uint32_t last_alarm_id;                                       // Last generated alarm token.
static uint32_t pio_owner[KERNEL_MAX_PIO];                           // Owning process IDs, indexed by PIO handle minus one.
static uint32_t gpio_irq_owner[KERNEL_MAX_GPIO_IRQ];                 // Owning process IDs for GPIO edge interrupts.
static uint32_t gpio_irq_events[KERNEL_MAX_GPIO_IRQ];                // Enabled edge masks for GPIO interrupts.
static struct kernel_semaphore gpio_irq_signal[KERNEL_MAX_GPIO_IRQ]; // Coalesced GPIO event signals.
static struct
{
    uint32_t owner;
    bool active;
    struct thread *waiter;
    struct kernel_semaphore signal;
} spi_dma[2];
static struct thread idle[KERNEL_CORES];                             // Whether this entry is a kernel idle thread.
static uint8_t idle_stack[KERNEL_CORES][IDLE_STACK_SIZE] __attribute__((aligned(8)));
static unsigned last_slot = KERNEL_MAX_PROCESSES - 1;           // Round-robin cursor shared by both cores.
static struct
{
    struct thread *thread; // Thread queued by an IRQ event.
    uint32_t id; // Thread generation to reject stale queue entries.
} irq_queue[KERNEL_MAX_PROCESSES]; // FIFO of IRQ-woken threads.
static unsigned irq_queue_count; // Number of queued IRQ-woken threads.
static bool normal_due[KERNEL_CORES]; // Whether a core owes a normal turn after an IRQ turn.
static uint32_t ticks;                                          // the kernel's clock: core 0's timer interrupts so far
static uint64_t uptime_ticks;                                   // does not wrap with ticks; for thread ages
static uint32_t last_id;                                        // the id given to the most recently created thread
static uint8_t dmesg_ring_buffer[DMESG_RING_BUFFER_SIZE] = {0}; // Packed circular kernel message buffer.
static uint64_t dmesg_start;                                    // position of the oldest message still in the buffer
static uint64_t dmesg_end;                                      // position the next message will be written at
static bool started = false;                                    // Whether the scheduler has started.

/**
 * @brief Packed kernel message ring header.
 */
struct message_header
{
    uint16_t size;           // bytes the whole message takes, this header included
    uint8_t severity;        // an enum severity
    uint8_t category_length; // characters of category; the rest of the message is text
    uint32_t tick;           // when it was written
};

_Static_assert(DMESG_RING_BUFFER_SIZE >= sizeof(struct message_header) + KERNEL_MESSAGE_CATEGORY_SIZE + KERNEL_MESSAGE_TEXT_SIZE, "the message buffer must have room for the longest message");

/**
 * @brief Kernel-owned private heap allocation descriptor.
 */
struct heap_block
{
    struct thread *owner; // Owning thread or process identifier.
    uint32_t owner_id;    // Saved owner ID to detect slot reuse.
    uintptr_t start;      // Start address or timestamp, according to the containing object.
    size_t size;          // Size in bytes.
    size_t requested;     // Number of bytes requested by the caller.
    bool allocated;       // Whether this block is currently allocated.
};

static struct kernel_mutex heap_mutex;                        // one thread at a time in malloc() and free()
static struct kernel_mutex bus_mutex[3][KERNEL_PWM_SLICES];  // Per-controller I2C/SPI and per-slice PWM transaction locks.
static struct heap_block heap_blocks[KERNEL_MAX_HEAP_BLOCKS]; // Kernel-owned heap block descriptors.
static uint32_t heap_used;                                    // Currently charged heap and stack bytes.
static uint32_t heap_peak;                                    // Peak charged heap and stack bytes.
static uint32_t heap_stack_bytes;                             // how much of heap_used is thread stacks
static uint32_t thread_stack_bytes;                           // Nested-thread stacks outside process arenas.
static uint32_t arena_bytes;                                  // Total allocated process arena bytes.
static uint32_t kernel_stack_peak[KERNEL_CORES];              // Observed kernel stack high-water marks per core.
struct thread *kernel_current[KERNEL_CORES];

/**
 * @brief Stack overflowed.
 * @param t Thread to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool stack_overflowed(const struct thread *t)
{
    const uint8_t *guard = t->stack_limit;
    if (guard == NULL)
    {
        return false;
    }

    if (t->sp == NULL)
    {
        return true;
    }

    for (unsigned i = 0; i < STACK_GUARD_BYTES; i++)
    {
        if (guard[i] != STACK_FILL)
        {
            return true;
        }
    }

    // A thread can also step over the guard without writing to it, by
    // reserving a large local variable. Then its stack pointer gives it away.
    return arch_sp_is_below(t->sp, t->stack_limit);
}

/**
 * @brief Sample kernel stack.
 * @param core Core number.
 * @returns None.
 */
static void sample_kernel_stack(unsigned core)
{
    uint32_t size; // Size.
    uint32_t used; // Used.
    arch_kernel_stack_info(core, &size, &used);
    if (used > kernel_stack_peak[core])
    {
        kernel_stack_peak[core] = used;
    }
}

/**
 * @brief Ready.
 * @param t Thread to operate on.
 * @param now Current microsecond timestamp.
 * @returns None.
 */
static void ready(struct thread *t, uint32_t now)
{
    t->state = PROCESS_READY;
    t->wait_timed = false;
    if (!t->ready_waiting)
    {
        t->ready_waiting = true;
        t->ready_since = now;
    }
}

/**
 * @brief Remove an IRQ queue entry while preserving FIFO order.
 * @param index Queue index to remove.
 * @returns None.
 */
static void irq_queue_remove(unsigned index)
{
    if (index >= irq_queue_count)
    {
        return;
    }

    for (unsigned i = index + 1; i < irq_queue_count; i++)
    {
        irq_queue[i - 1] = irq_queue[i];
    }

    irq_queue_count--;
}

/**
 * @brief Queue a ready thread behind earlier IRQ-woken threads.
 * @param t Thread to queue.
 * @returns None.
 */
static void irq_queue_push(struct thread *t)
{
    if (!t || t->irq_queued || t->state != PROCESS_READY)
    {
        return;
    }

    for (unsigned i = 0; i < irq_queue_count;)
    {
        struct thread *queued = irq_queue[i].thread;
        if (queued->id != irq_queue[i].id || queued->state != PROCESS_READY)
        {
            if (queued->id == irq_queue[i].id)
            {
                queued->irq_queued = false;
            }

            irq_queue_remove(i);
        }

        else
        {
            i++;
        }
    }

    if (irq_queue_count < KERNEL_MAX_PROCESSES)
    {
        irq_queue[irq_queue_count].thread = t;
        irq_queue[irq_queue_count].id = t->id;
        irq_queue_count++;
        t->irq_queued = true;
    }
}

/**
 * @brief Take the oldest IRQ-woken thread that is available to a core.
 * @returns Available IRQ thread, or NULL when none is ready.
 */
static struct thread *irq_queue_pop(void)
{
    for (unsigned i = 0; i < irq_queue_count;)
    {
        struct thread *t = irq_queue[i].thread;
        if (t->id != irq_queue[i].id || t->state != PROCESS_READY)
        {
            if (t->id == irq_queue[i].id)
            {
                t->irq_queued = false;
            }

            irq_queue_remove(i);
            continue;
        }

        if (t->on_core)
        {
            i++;
            continue;
        }

        t->irq_queued = false;
        irq_queue_remove(i);
        return t;
    }

    return NULL;
}

/**
 * @brief Select the next normal ready thread without bypassing the IRQ FIFO.
 * @returns Normal ready thread, or NULL when none is available.
 */
static struct thread *normal_ready(void)
{
    for (unsigned i = 1; i <= KERNEL_MAX_PROCESSES; i++)
    {
        unsigned slot = (last_slot + i) % KERNEL_MAX_PROCESSES;
        if (threads[slot].state == PROCESS_READY && !threads[slot].on_core && !threads[slot].irq_queued)
        {
            last_slot = slot;
            return &threads[slot];
        }
    }

    return NULL;
}

/**
 * @brief Stop ready wait.
 * @param t Thread to operate on.
 * @param now Current microsecond timestamp.
 * @returns None.
 */
static void stop_ready_wait(struct thread *t, uint32_t now)
{
    if (t->ready_waiting)
    {
        t->cpu_wait_us += (uint32_t)(now - t->ready_since);
        t->ready_waiting = false;
    }
}

/**
 * @brief Wake waiters.
 * @param object Synchronization object whose waiters should wake.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool wake_waiters(const void *object)
{
    bool woke = false;
    uint32_t now = 0;
    for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->state == PROCESS_BLOCKED && t->waiting_for == object)
        {
            if (!woke)
            {
                now = arch_micros();
            }

            ready(t, now);
            woke = true;
        }
    }

    return woke;
}

/**
 * @brief Wake waiters and queue them behind earlier IRQ-woken threads.
 * @param object Synchronization object whose waiters should wake.
 * @returns True when at least one waiter was woken.
 */
static bool wake_waiters_irq(const void *object)
{
    bool woke = false;
    uint32_t now = arch_micros();
    for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->state == PROCESS_BLOCKED && t->waiting_for == object)
        {
            ready(t, now);
            irq_queue_push(t);
            woke = true;
        }
    }

    return woke;
}

/**
 * @brief Track mutex.
 * @param t Thread to operate on.
 * @param m Mutex to operate on.
 * @returns None.
 */
static void track_mutex(struct thread *t, struct kernel_mutex *m)
{
    if (t)
    {
        m->next_owned = t->mutexes;
        t->mutexes = m;
    }
}

/**
 * @brief Untrack mutex.
 * @param t Thread to operate on.
 * @param m Mutex to operate on.
 * @returns None.
 */
static void untrack_mutex(struct thread *t, struct kernel_mutex *m)
{
    if (!t)
    {
        return;
    }

    struct kernel_mutex **link = &t->mutexes;
    while (*link && *link != m)
    {
        link = &(*link)->next_owned;
    }

    if (*link)
    {
        *link = m->next_owned;
    }

    m->next_owned = NULL;
}

/**
 * @brief Release process mutexes.
 * @param t Thread to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool release_process_mutexes(struct thread *t)
{
    bool woke = false;
    if (t && t->process_owner)
    {
        if (region_state.owner == t->process_id)
        {
            release_shared_region_locked();
        }

        for (unsigned i = 0; i < KERNEL_MAX_GPIO_IRQ; i++)
        {
            if (gpio_irq_owner[i] == t->process_id)
            {
                arch_gpio_irq_close(i, gpio_irq_events[i]);
                gpio_irq_owner[i] = 0;
                gpio_irq_events[i] = 0;
                gpio_irq_signal[i].count = 0;
                woke |= wake_waiters(&gpio_irq_signal[i]);
            }
        }

        for (unsigned i = 0; i < KERNEL_MAX_PIO; i++)
        {
            if (pio_owner[i] == t->process_id)
            {
                arch_pio_close(i + 1);
                pio_owner[i] = 0;
            }
        }

        for (unsigned i = 0; i < 2; i++)
        {
            if (spi_dma[i].owner == t->process_id)
            {
                arch_spi_dma_close(i);
                spi_dma[i].owner = 0;
                spi_dma[i].active = false;
                spi_dma[i].waiter = NULL;
                spi_dma[i].signal.count = 0;
            }
        }

        for (unsigned i = 0; i < KERNEL_ALARMS; i++)
        {
            struct kernel_alarm *alarm = &alarms[i];
            if (alarm->owner == t->process_id)
            {
                arch_alarm_cancel(alarm->hardware_id);
                alarm->id = 0;
                alarm->owner = 0;
                alarm->signal.count = 0;
                woke |= wake_waiters(&alarm->signal);
            }
        }
    }

    while (t && t->mutexes)
    {
        struct kernel_mutex *m = t->mutexes;
        t->mutexes = m->next_owned;
        m->next_owned = NULL;
        if (m->owner == t)
        {
            m->owner = NULL;
            woke |= wake_waiters(m);
        }
    }

    return woke;
}

/**
 * @brief Implement process-owned PIO allocation in privileged context.
 * @param config Flash-resident program and state-machine configuration.
 * @returns Nonzero handle, or zero when unavailable.
 */
static uint32_t kernel_pio_open_impl(const struct kernel_pio_config *config)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !config)
    {
        return 0;
    }

    struct kernel_pio_config copy;
    memcpy(&copy, config, sizeof copy);
    if (!copy.instructions || !copy.length || copy.length > 32 || copy.origin < -1 || copy.origin >= 32 ||
        copy.set_pin == copy.in_pin || !copy.push_threshold || copy.push_threshold > 32 ||
        copy.initial_x > 31 || !copy.clock_div || !arch_flash_contains((uintptr_t)copy.instructions, copy.length * sizeof(uint16_t)))
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    uint32_t handle = arch_pio_open(&copy);
    if (handle && handle <= KERNEL_MAX_PIO)
    {
        pio_owner[handle - 1] = caller->process_id;
    }

    else
    {
        handle = 0;
    }

    arch_unlock(lock);
    return handle;
}

/**
 * @brief Implement process-owned PIO FIFO reads in privileged context.
 * @param handle Process-owned PIO handle.
 * @param value Destination for the FIFO word.
 * @returns True when a word was read, false if empty or invalid.
 */
static bool kernel_pio_read_impl(uint32_t handle, uint32_t *value)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !handle || handle > KERNEL_MAX_PIO || !value)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    if (pio_owner[handle - 1] != caller->process_id)
    {
        arch_unlock(lock);
        return false;
    }

    bool available = arch_pio_read(handle, value);
    arch_unlock(lock);
    return available;
}

/**
 * @brief Implement process-owned PIO release in privileged context.
 * @param handle Process-owned PIO handle.
 * @returns True when released, false if invalid or already closed.
 */
static bool kernel_pio_close_impl(uint32_t handle)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !handle || handle > KERNEL_MAX_PIO)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    if (pio_owner[handle - 1] != caller->process_id)
    {
        arch_unlock(lock);
        return false;
    }

    bool closed = arch_pio_close(handle);
    if (closed)
    {
        pio_owner[handle - 1] = 0;
    }

    arch_unlock(lock);
    return closed;
}

/**
 * @brief Claim a GPIO edge interrupt for the calling process.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns One-based handle, or zero when invalid or already owned.
 */
static uint32_t kernel_gpio_irq_open_impl(unsigned pin, uint32_t events)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || pin >= KERNEL_MAX_GPIO_IRQ || !events ||
        (events & ~(KERNEL_GPIO_IRQ_FALL | KERNEL_GPIO_IRQ_RISE)))
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    if (gpio_irq_owner[pin] == caller->process_id && gpio_irq_events[pin] == events)
    {
        arch_unlock(lock);
        return pin + 1;
    }

    if (gpio_irq_owner[pin] || !arch_gpio_irq_open(pin, events))
    {
        arch_unlock(lock);
        return 0;
    }

    gpio_irq_owner[pin] = caller->process_id;
    gpio_irq_events[pin] = events;
    gpio_irq_signal[pin].count = 0;
    arch_unlock(lock);
    return pin + 1;
}

/**
 * @brief Wait for a GPIO edge event or a scheduler timeout.
 * @param handle Process-owned GPIO IRQ handle.
 * @param timeout_ms Maximum wait in milliseconds.
 * @returns Zero when blocked, one for an event, two for timeout/cancellation/invalid handle.
 */
static unsigned kernel_gpio_irq_wait_impl(uint32_t handle, uint32_t timeout_ms)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !handle || handle > KERNEL_MAX_GPIO_IRQ || timeout_ms > 60000)
    {
        return 2;
    }

    unsigned pin = handle - 1;
    struct kernel_semaphore *signal = &gpio_irq_signal[pin];
    uint32_t lock = arch_lock();
    if (gpio_irq_owner[pin] != caller->process_id || caller->cancel_requested)
    {
        arch_unlock(lock);
        return 2;
    }

    if (signal->count)
    {
        signal->count = 0;
        caller->wait_expired = false;
        arch_unlock(lock);
        return 1;
    }

    if (caller->wait_expired && caller->waiting_for == signal)
    {
        caller->wait_expired = false;
        arch_unlock(lock);
        return 2;
    }

    if (!timeout_ms)
    {
        arch_unlock(lock);
        return 2;
    }

    caller->waiting_for = signal;
    caller->wake_tick = ticks + (timeout_ms + KERNEL_TICK_MS - 1) / KERNEL_TICK_MS;
    caller->wait_timed = true;
    caller->wait_expired = false;
    caller->state = PROCESS_BLOCKED;
    arch_unlock(lock);
    arch_pend_switch();
    return 0;
}

/**
 * @brief Release a GPIO edge interrupt owned by the calling process.
 * @param handle Process-owned GPIO IRQ handle.
 * @returns True when released, false if invalid or not owned.
 */
static bool kernel_gpio_irq_close_impl(uint32_t handle)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !handle || handle > KERNEL_MAX_GPIO_IRQ)
    {
        return false;
    }

    unsigned pin = handle - 1;
    uint32_t lock = arch_lock();
    if (gpio_irq_owner[pin] != caller->process_id)
    {
        arch_unlock(lock);
        return false;
    }

    arch_gpio_irq_close(pin, gpio_irq_events[pin]);
    gpio_irq_owner[pin] = 0;
    gpio_irq_events[pin] = 0;
    gpio_irq_signal[pin].count = 0;
    bool woke = wake_waiters(&gpio_irq_signal[pin]);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    return true;
}

/**
 * @brief Find alarm.
 * @param id Object or scheduler identifier.
 * @returns Result of the operation.
 */
static struct kernel_alarm *find_alarm(uint32_t id)
{
    for (unsigned i = 0; i < KERNEL_ALARMS; i++)
    {
        if (alarms[i].id == id && id)
        {
            return &alarms[i];
        }
    }

    return NULL;
}

/**
 * @brief Implement alarm create in privileged kernel context.
 * @param period_ms Repeating period in milliseconds.
 * @returns Result of the operation.
 */
static uint32_t kernel_alarm_create_impl(uint32_t period_ms)
{
    struct thread *caller = self();
    if (!caller || !caller->process_id || !period_ms || period_ms > 60000)
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_ALARMS; i++)
    {
        struct kernel_alarm *alarm = &alarms[i];
        if (alarm->id)
        {
            continue;
        }

        uint32_t id = ++last_alarm_id;
        if (!id)
        {
            id = ++last_alarm_id;
        }

        int32_t hardware = arch_alarm_schedule(period_ms, id);
        if (hardware >= 0)
        {
            alarm->id = id;
            alarm->owner = caller->process_id;
            alarm->period_ms = period_ms;
            alarm->hardware_id = hardware;
            alarm->signal.count = 0;
            arch_unlock(lock);
            return id;
        }

        break;
    }

    arch_unlock(lock);
    return 0;
}

/**
 * @brief Implement alarm cancel in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_alarm_cancel_impl(uint32_t id)
{
    uint32_t lock = arch_lock();
    struct thread *caller = self();
    struct kernel_alarm *alarm = find_alarm(id);
    if (!caller || !alarm || alarm->owner != caller->process_id)
    {
        arch_unlock(lock);
        return false;
    }

    arch_alarm_cancel(alarm->hardware_id);
    alarm->id = 0;
    alarm->owner = 0;
    alarm->signal.count = 0;
    bool woke = wake_waiters(&alarm->signal);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    return true;
}

/**
 * @brief Implement alarm wait in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns Result of the operation.
 */
static unsigned kernel_alarm_wait_impl(uint32_t id)
{
    uint32_t lock = arch_lock();
    struct thread *caller = self();
    struct kernel_alarm *alarm = find_alarm(id);
    if (!caller || !alarm || alarm->owner != caller->process_id || caller->cancel_requested)
    {
        arch_unlock(lock);
        return 2;
    }

    arch_unlock(lock);
    return syscall_semaphore_wait(&alarm->signal, true);
}

/**
 * @brief Self.
 * @returns Result of the operation.
 */
static struct thread *self(void)
{
    return kernel_current[arch_core()];
}

/**
 * @brief Perform owner for process management.
 * @param t Thread to operate on.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct thread *process_owner(const struct thread *t)
{
    if (!t || !t->process_id)
    {
        return NULL;
    }

    if (t->process_owner)
    {
        return (struct thread *)t;
    }

    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct thread *owner = &threads[i];
        if (owner->process_owner && owner->process_id == t->process_id && owner->state != PROCESS_UNUSED)
        {
            return owner;
        }
    }

    return NULL;
}

/**
 * @brief Range contains.
 * @param start Start supplied by the caller.
 * @param size Size in bytes.
 * @param address Fault address when available.
 * @param length Length supplied by the caller.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool range_contains(uintptr_t start, size_t size, uintptr_t address, size_t length)
{
    return start && address >= start && address - start <= size && length <= size - (address - start);
}

/**
 * @brief Perform writable for process management.
 * @param t Thread to operate on.
 * @param address Fault address when available.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_writable(const struct thread *t, uintptr_t address, size_t size)
{
    if (t == NULL || t->privileged)
    {
        return true;
    }

    if (range_contains((uintptr_t)shared_memory, KERNEL_SHARED_SIZE, address, size))
    {
        return true;
    }

    if (!t->arena)
    {
        return false;
    }

    return range_contains((uintptr_t)t->stack_limit, t->stack_size, address, size) ||
           range_contains((uintptr_t)t->heap_start, t->heap_size, address, size);
}

/**
 * @brief Perform readable for process management.
 * @param t Thread to operate on.
 * @param address Fault address when available.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_readable(const struct thread *t, uintptr_t address, size_t size)
{
    return process_writable(t, address, size) || arch_flash_contains(address, size) ||
           range_contains((uintptr_t)shared_memory + KERNEL_SHARED_SIZE, SHARED_CACHE_REGION_SIZE, address, size);
}

static bool vfs_readable(const void *context, uintptr_t address, size_t size)
{
    return process_readable((const struct thread *)context, address, size);
}

static bool vfs_writable(const void *context, uintptr_t address, size_t size)
{
    return process_writable((const struct thread *)context, address, size);
}

/**
 * @brief Perform string for process management.
 * @param t Thread to operate on.
 * @param text NUL-terminated text.
 * @param limit Limit supplied by the caller.
 * @param writable Writable supplied by the caller.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_string(const struct thread *t, const char *text, size_t limit, bool writable)
{
    if (text == NULL)
    {
        return false;
    }

    for (size_t i = 0; i < limit; i++)
    {
        if (!(writable ? process_writable(t, (uintptr_t)text + i, 1) : process_readable(t, (uintptr_t)text + i, 1)))
        {
            return false;
        }

        if (text[i] == '\0')
        {
            return true;
        }
    }

    return true;
}

/**
 * @brief Copy process name.
 * @param out Destination populated on success.
 * @param name Command or execution-context name.
 * @returns None.
 */
static void copy_process_name(char *out, const char *name)
{
    size_t n = 0;
    while (n + 1 < KERNEL_PROCESS_NAME_SIZE && name[n])
    {
        out[n] = name[n];
        n++;
    }

    out[n] = '\0';
}

/**
 * @brief Heap operation end.
 * @returns None.
 */
static void heap_operation_end(void)
{
    uint32_t lock = arch_lock();
    struct thread *t = self();
    bool cancel = false;
    if (t && t->heap_operation)
    {
        t->heap_operation = false;
        cancel = t->cancel_pending;
    }

    arch_unlock(lock);
    if (cancel)
    {
        process_exit_impl();
    }
}

/**
 * @brief Init thread.
 * @param t Thread to operate on.
 * @param name Command or execution-context name.
 * @param stack Stack base address.
 * @param stack_size Stack size in bytes.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @returns None.
 */
static void init_thread(struct thread *t, const char *name, uint8_t *stack, size_t stack_size, process_entry_t entry, void *arg)
{
    copy_process_name(t->name_storage, name);
    t->name = t->name_storage;
    if (++last_id == 0)
    {
        ++last_id;
    }

    t->id = last_id;
    t->last_core = -1;
    t->cpu_us = 0;
    memset(t->cpu_us_core, 0, sizeof t->cpu_us_core);
    t->cpu_wait_us = 0;
    t->created_tick = uptime_ticks;
    t->ready_since = 0;
    t->ready_waiting = false;
    t->heap_bytes = 0;
    t->storage = NULL;
    t->process_id = 0;
    t->parent_id = 0;
    t->process_owner = false;
    t->thread_stack_allocation = NULL;
    t->heap_operation = false;
    t->cancel_pending = false;
    t->cancel_requested = false;
    t->wait_timed = false;
    t->wait_expired = false;
    t->irq_queued = false;
    t->privileged = false;
    t->arena_owned = false;
    t->arena = NULL;
    t->arena_allocation = NULL;
    t->heap_start = NULL;
    t->heap_size = 0;
    t->heap_cursor = 0;
    t->mutexes = NULL;
    t->stack_limit = stack;
    t->stack_size = stack_size;
    t->sp = arch_init_stack(stack + stack_size, entry, arg);
    ready(t, arch_micros());
}

/**
 * @brief Idle thread.
 * @param arg Opaque entry argument.
 * @returns None.
 */
static void idle_thread(void *arg)
{
    (void)arg;
    // Sleep until this core's tick or a nudge from the other core, then let
    // the scheduler look for a thread that has become ready.
    for (;;)
    {
        arch_idle();
        thread_yield();
    }
}

/**
 * @brief Terminate children.
 * @param process_id Process id supplied by the caller.
 * @returns None.
 */
static void terminate_children(uint32_t process_id)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct thread *t = &threads[i];
        if (t->process_owner || t->process_id != process_id || t->state == PROCESS_UNUSED)
        {
            continue;
        }

        t->state = t->on_core ? PROCESS_EXITING : PROCESS_UNUSED;
        t->ready_waiting = false;
        if (!t->on_core)
        {
            release_process_mutexes(t);
        }
    }
}

/**
 * @brief Cancel children.
 * @param process_id Process id supplied by the caller.
 * @returns None.
 */
static void cancel_children(uint32_t process_id)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct thread *t = &threads[i];
        if (t->process_owner || t->process_id != process_id || t->state == PROCESS_UNUSED)
        {
            continue;
        }

        t->cancel_requested = true;
        if (t->state == PROCESS_SLEEPING || t->state == PROCESS_BLOCKED)
        {
            t->waiting_for = NULL;
            ready(t, arch_micros());
        }
    }
}

/**
 * @brief Implement exit in privileged kernel context.
 * @returns None.
 */
static void process_exit_impl(void)
{
    // From here on no scheduler chooses this thread again. Its slot and
    // stack stay reserved until the switch below has moved off this stack,
    // which is when kernel_pick_next() clears on_core. The stack is given
    // back to the heap some time after that, by free_ended_stacks().
    uint32_t lock = arch_lock();
    struct thread *t = self();
    if (t->process_owner)
    {
        record_process_exit(t->process_id, t->cancel_requested ? PROCESS_EXIT_CANCELLED : PROCESS_EXIT_NORMAL);
        terminate_children(t->process_id);
    }

    t->state = PROCESS_UNUSED;
    t->ready_waiting = false;
    bool woke = release_process_mutexes(t);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    arch_pend_switch();
}

/**
 * @brief Implement kill in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_kill_impl(uint32_t id)
{
    if (!id)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct thread *t = &threads[i];
        if (t->id != id || t->state == PROCESS_UNUSED || t->state == PROCESS_EXITING)
        {
            continue;
        }

        if (t->privileged && t->arena_owned)
        {
            arch_unlock(lock);
            return false;
        }

        if (t->heap_operation)
        {
            if (t->process_owner)
            {
                record_process_exit(t->process_id, PROCESS_EXIT_KILLED);
            }

            t->cancel_pending = true;
            arch_unlock(lock);
            return true;
        }

        if (t->process_owner)
        {
            record_process_exit(t->process_id, PROCESS_EXIT_KILLED);
            terminate_children(t->process_id);
        }

        if (t == self())
        {
            arch_unlock(lock);
            process_exit_impl();
            return true;
        }

        t->state = t->on_core ? PROCESS_EXITING : PROCESS_UNUSED;
        t->ready_waiting = false;
        if (!t->on_core)
        {
            release_process_mutexes(t);
        }

        arch_unlock(lock);
        arch_wake_cores();
        return true;
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Implement cancel in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_cancel_impl(uint32_t id)
{
    if (!id)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct thread *t = &threads[i];
        if (t->id != id || t->state == PROCESS_UNUSED || t->state == PROCESS_EXITING)
        {
            continue;
        }

        if (t->privileged && t->arena_owned)
        {
            arch_unlock(lock);
            return false;
        }

        if (t->cancel_requested)
        {
            if (t->process_owner)
            {
                cancel_children(t->process_id);
            }

            arch_unlock(lock);
            if (t->process_owner)
            {
                arch_wake_cores();
            }

            return true;
        }

        t->cancel_requested = true;
        if (t->process_owner)
        {
            cancel_children(t->process_id);
        }

        if (t->state == PROCESS_SLEEPING || t->state == PROCESS_BLOCKED)
        {
            t->waiting_for = NULL;
            ready(t, arch_micros());
        }

        arch_unlock(lock);
        arch_wake_cores();
        return true;
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Implement cancelled in privileged kernel context.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_cancelled_impl(void)
{
    uint32_t lock = arch_lock();
    struct thread *t = self();
    bool cancelled = false;
    if (t)
    {
        struct thread *owner = process_owner(t);
        cancelled = t->cancel_requested || (t->process_id && !t->process_owner && (!owner || owner->cancel_requested));
    }

    arch_unlock(lock);
    return cancelled;
}

/**
 * @brief Implement cancel requested in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_cancel_requested_impl(uint32_t id)
{
    if (!id)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (threads[i].id == id && threads[i].state != PROCESS_UNUSED)
        {
            bool requested = threads[i].cancel_requested;
            arch_unlock(lock);
            return requested;
        }
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Implement exists in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool process_exists_impl(uint32_t id)
{
    if (!id)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (threads[i].id == id && threads[i].state != PROCESS_UNUSED)
        {
            arch_unlock(lock);
            return true;
        }
    }

    for (unsigned i = 0; i < KERNEL_CORES; i++)
    {
        if (idle[i].id == id)
        {
            arch_unlock(lock);
            return true;
        }
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Implement current id in privileged kernel context.
 * @returns Result of the operation.
 */
static uint32_t process_current_id_impl(void)
{
    uint32_t lock = arch_lock();
    struct thread *t = self();
    uint32_t id = t ? t->process_id : 0;
    arch_unlock(lock);
    return id;
}

/**
 * @brief Implement is idle in privileged kernel context.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_is_idle_impl(uint32_t id)
{
    if (!id)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        if (idle[core].id == id)
        {
            arch_unlock(lock);
            return true;
        }
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Thread sleep impl.
 * @param ms Ms supplied by the caller.
 * @returns None.
 */
static void thread_sleep_impl(uint32_t ms)
{
    uint32_t lock = arch_lock();
    if (self()->cancel_requested)
    {
        arch_unlock(lock);
        return;
    }

    self()->wake_tick = ticks + ms / KERNEL_TICK_MS;
    self()->state = PROCESS_SLEEPING;
    arch_unlock(lock);

    // Not ready any more, so this returns only after kernel_tick() wakes us
    arch_pend_switch();
}

/**
 * @brief Implement mutex lock in privileged kernel context.
 * @param m Mutex to operate on.
 * @returns None.
 */
static void kernel_mutex_lock_impl(struct kernel_mutex *m)
{
    for (;;)
    {
        uint32_t lock = arch_lock();
        if (m->owner == NULL)
        {
            m->owner = self();
            track_mutex(self(), m);
            if (m == &heap_mutex && m->owner)
            {
                m->owner->heap_operation = true;
            }

            arch_unlock(lock);
            return;
        }

        if (m->owner == self())
        {
            const char *name = self()->name;
            arch_unlock(lock);
            panic("kernel_mutex_lock: '%s' already holds this mutex", name);
        }

        // Another thread holds it. Stop being ready until it is unlocked,
        // then go round again, because a different thread may get there first.
        self()->waiting_for = m;
        self()->state = PROCESS_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

/**
 * @brief Syscall mutex lock.
 * @param m Mutex to operate on.
 * @param cancelable Whether cancellation may interrupt the wait.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool syscall_mutex_lock(struct kernel_mutex *m, bool cancelable)
{
    if (m == NULL)
    {
        return false;
    }

    struct thread *t = self();
    if (t == NULL)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    if (m->owner == t)
    {
        arch_unlock(lock);
        panic("kernel_mutex_lock: '%s' already holds this mutex", t->name);
    }

    if (cancelable && t->cancel_requested)
    {
        arch_unlock(lock);
        return true;
    }

    if (m->owner == NULL)
    {
        m->owner = t;
        track_mutex(t, m);
        arch_unlock(lock);
        return true;
    }

    t->waiting_for = m;
    t->state = PROCESS_BLOCKED;
    arch_unlock(lock);
    arch_pend_switch();
    return false;
}

/**
 * @brief Implement mutex try lock in privileged kernel context.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_mutex_try_lock_impl(struct kernel_mutex *m)
{
    if (!m)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    struct thread *t = self();
    if (m->owner)
    {
        arch_unlock(lock);
        return false;
    }

    m->owner = t;
    track_mutex(t, m);
    if (m == &heap_mutex && t)
    {
        t->heap_operation = true;
    }

    arch_unlock(lock);
    return true;
}

/**
 * @brief Implement mutex lock cancelable in privileged kernel context.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_mutex_lock_cancelable_impl(struct kernel_mutex *m)
{
    for (;;)
    {
        uint32_t lock = arch_lock();
        struct thread *t = self();
        if (m->owner == t)
        {
            const char *name = t->name;
            arch_unlock(lock);
            panic("kernel_mutex_lock: '%s' already holds this mutex", name);
        }

        if (t->cancel_requested)
        {
            arch_unlock(lock);
            return false;
        }

        if (m->owner == NULL)
        {
            m->owner = t;
            track_mutex(t, m);
            arch_unlock(lock);
            return true;
        }

        t->waiting_for = m;
        t->state = PROCESS_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

/**
 * @brief Implement mutex unlock in privileged kernel context.
 * @param m Mutex to operate on.
 * @returns None.
 */
static void kernel_mutex_unlock_impl(struct kernel_mutex *m)
{
    uint32_t lock = arch_lock();
    if (m->owner != self())
    {
        const char *name = self()->name;
        arch_unlock(lock);
        panic("kernel_mutex_unlock: '%s' does not hold this mutex", name);
    }

    m->owner = NULL;
    untrack_mutex(self(), m);

    // Wake every thread that was waiting for this mutex. Each tries again
    // when its turn comes; the first to run takes it and the rest block again.
    bool woke = wake_waiters(m);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }
}

/**
 * @brief Resolve a kernel-owned peripheral mutex.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns Mutex pointer, or NULL when invalid.
 */
static struct kernel_mutex *kernel_bus_mutex(enum kernel_bus bus, unsigned index)
{
    if ((bus == KERNEL_BUS_I2C || bus == KERNEL_BUS_SPI) && index < 2)
    {
        return &bus_mutex[bus][index];
    }

    if (bus == KERNEL_BUS_PWM && index < KERNEL_PWM_SLICES)
    {
        return &bus_mutex[bus][index];
    }

    return NULL;
}

/**
 * @brief Acquire a peripheral mutex without holding the scheduler lock while blocked.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns Zero when blocked, one when acquired, two when invalid or canceled.
 */
static unsigned kernel_bus_lock_impl(enum kernel_bus bus, unsigned index)
{
    struct kernel_mutex *m = kernel_bus_mutex(bus, index);
    struct thread *t = self();
    if (!m || !t || t->cancel_requested)
    {
        return 2;
    }

    uint32_t lock = arch_lock();
    if (m->owner == t)
    {
        arch_unlock(lock);
        return 2;
    }

    if (!m->owner)
    {
        m->owner = t;
        track_mutex(t, m);
        arch_unlock(lock);
        return 1;
    }

    t->waiting_for = m;
    t->state = PROCESS_BLOCKED;
    arch_unlock(lock);
    arch_pend_switch();
    return 0;
}

/**
 * @brief Try to acquire a kernel-owned peripheral mutex.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns True when acquired, false when busy or invalid.
 */
static bool kernel_bus_try_lock_impl(enum kernel_bus bus, unsigned index)
{
    struct kernel_mutex *m = kernel_bus_mutex(bus, index);
    return m && kernel_mutex_try_lock_impl(m);
}

/**
 * @brief Release a kernel-owned peripheral mutex held by the calling thread.
 * @param bus Peripheral family.
 * @param index Controller or PWM slice index.
 * @returns True when released, false if invalid or not owned.
 */
static bool kernel_bus_unlock_impl(enum kernel_bus bus, unsigned index)
{
    struct kernel_mutex *m = kernel_bus_mutex(bus, index);
    struct thread *t = self();
    if (!m || !t)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    if (m->owner != t)
    {
        arch_unlock(lock);
        return false;
    }

    m->owner = NULL;
    untrack_mutex(t, m);
    bool woke = wake_waiters(m);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    return true;
}

/**
 * @brief Implement semaphore wait in privileged kernel context.
 * @param s Semaphore to operate on.
 * @returns None.
 */
static void kernel_semaphore_wait_impl(struct kernel_semaphore *s)
{
    for (;;)
    {
        uint32_t lock = arch_lock();
        if (s->count > 0)
        {
            s->count--;
            arch_unlock(lock);
            return;
        }

        // Nothing to take yet. Stop being ready until a signal arrives, then
        // go round again, because another waiting thread may take it first.
        self()->waiting_for = s;
        self()->state = PROCESS_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

/**
 * @brief Syscall semaphore wait.
 * @param s Semaphore to operate on.
 * @param cancelable Whether cancellation may interrupt the wait.
 * @returns Result of the operation.
 */
static unsigned syscall_semaphore_wait(struct kernel_semaphore *s, bool cancelable)
{
    if (s == NULL)
    {
        return 2;
    }

    struct thread *t = self();
    if (t == NULL)
    {
        return 2;
    }

    uint32_t lock = arch_lock();
    if (cancelable && t->cancel_requested)
    {
        arch_unlock(lock);
        return 2;
    }

    if (s->count > 0)
    {
        s->count--;
        arch_unlock(lock);
        return 1;
    }

    t->waiting_for = s;
    t->state = PROCESS_BLOCKED;
    arch_unlock(lock);
    arch_pend_switch();
    return 0;
}

/**
 * @brief Record the first outcome for a process owner while holding the scheduler lock.
 * @param id Process owner ID.
 * @param reason Outcome to record.
 * @returns None.
 */
static void record_process_exit(uint32_t id, enum process_exit_reason reason)
{
    if (!id || reason == PROCESS_EXIT_UNKNOWN)
    {
        return;
    }

    for (unsigned i = 0; i < sizeof process_exits / sizeof process_exits[0]; i++)
    {
        if (process_exits[i].id == id)
        {
            return;
        }
    }

    process_exits[process_exit_next].id = id;
    process_exits[process_exit_next].reason = reason;
    process_exit_next = (process_exit_next + 1) % (sizeof process_exits / sizeof process_exits[0]);
}

/**
 * @brief Look up a recorded process owner outcome.
 * @param id Process owner ID.
 * @returns Recorded outcome, or PROCESS_EXIT_UNKNOWN.
 */
static enum process_exit_reason process_exit_reason_impl(uint32_t id)
{
    uint32_t lock = arch_lock();
    enum process_exit_reason reason = PROCESS_EXIT_UNKNOWN;
    for (unsigned i = 0; i < sizeof process_exits / sizeof process_exits[0]; i++)
    {
        if (process_exits[i].id == id && id)
        {
            reason = process_exits[i].reason;
            break;
        }
    }

    arch_unlock(lock);
    return reason;
}

/**
 * @brief Record a nonzero app entry result as a crash.
 * @param code App entry return code.
 * @returns None.
 */
static void process_exit_code_impl(int code)
{
    if (!code)
    {
        return;
    }

    uint32_t lock = arch_lock();
    struct thread *t = self();
    if (t && t->process_owner)
    {
        record_process_exit(t->process_id, PROCESS_EXIT_CRASHED);
    }

    arch_unlock(lock);
}

/**
 * @brief Implement semaphore wait cancelable in privileged kernel context.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_semaphore_wait_cancelable_impl(struct kernel_semaphore *s)
{
    for (;;)
    {
        uint32_t lock = arch_lock();
        struct thread *t = self();
        if (t->cancel_requested)
        {
            arch_unlock(lock);
            return false;
        }

        if (s->count > 0)
        {
            s->count--;
            arch_unlock(lock);
            return true;
        }

        t->waiting_for = s;
        t->state = PROCESS_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

/**
 * @brief Implement semaphore try wait in privileged kernel context.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_semaphore_try_wait_impl(struct kernel_semaphore *s)
{
    uint32_t lock = arch_lock();
    bool available = s->count > 0;
    if (available)
    {
        s->count--;
    }

    arch_unlock(lock);
    return available;
}

/**
 * @brief Implement semaphore signal in privileged kernel context.
 * @param s Semaphore to operate on.
 * @returns None.
 */
static void kernel_semaphore_signal_impl(struct kernel_semaphore *s)
{
    uint32_t lock = arch_lock();
    s->count++;
    bool woke = wake_waiters(s);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }
}

/**
 * @brief Heap charge.
 * @param t Thread to operate on.
 * @param size Size in bytes.
 * @returns None.
 */
static void heap_charge(struct thread *t, size_t size)
{
    t->heap_bytes += size;
    heap_used += size;
    if (heap_used > heap_peak)
    {
        heap_peak = heap_used;
    }
}

/**
 * @brief Free block.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct heap_block *free_block(void)
{
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        if (heap_blocks[i].owner == NULL)
        {
            return &heap_blocks[i];
        }
    }

    return NULL;
}

/**
 * @brief Owns block.
 * @param b B supplied by the caller.
 * @param t Thread to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool owns_block(const struct heap_block *b, const struct thread *t)
{
    struct thread *owner = process_owner(t);
    return owner && b->owner == owner && b->owner_id == owner->id;
}

/**
 * @brief Heap merge.
 * @param t Thread to operate on.
 * @returns None.
 */
static void heap_merge(struct thread *t)
{
    for (;;)
    {
        bool merged = false;
        for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS && !merged; i++)
        {
            struct heap_block *a = &heap_blocks[i];
            if (!owns_block(a, t) || a->allocated)
            {
                continue;
            }

            for (unsigned j = 0; j < KERNEL_MAX_HEAP_BLOCKS; j++)
            {
                struct heap_block *b = &heap_blocks[j];
                if (i == j || !owns_block(b, t) || b->allocated)
                {
                    continue;
                }

                if (a->start + a->size == b->start)
                {
                    a->size += b->size;
                    *b = (struct heap_block){0};
                    merged = true;
                    break;
                }
            }
        }

        if (!merged)
        {
            return;
        }
    }
}

/**
 * @brief Heap free block.
 * @param owner Owner supplied by the caller.
 * @param memory Memory supplied by the caller.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool heap_free_block(struct thread *owner, void *memory)
{
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        struct heap_block *b = &heap_blocks[i];
        if (b->owner && b->allocated && b->start == (uintptr_t)memory && owns_block(b, owner))
        {
            heap_used -= b->requested;
            owner->heap_bytes -= b->requested;
            b->requested = 0;
            b->allocated = false;
            heap_merge(owner);
            return true;
        }
    }

    return false;
}

/**
 * @brief Heap release.
 * @param t Thread to operate on.
 * @returns Result of the operation.
 */
static void *heap_release(struct thread *t)
{
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        struct heap_block *b = &heap_blocks[i];
        if (owns_block(b, t))
        {
            if (b->allocated)
            {
                heap_used -= b->requested;
            }

            *b = (struct heap_block){0};
        }
    }

    heap_stack_bytes -= t->stack_size;
    heap_used -= t->stack_size;
    arena_bytes -= KERNEL_ARENA_SIZE;
    t->heap_bytes = 0;
    t->arena_owned = false;
    t->arena = NULL;
    void *allocation = t->arena_allocation;
    t->arena_allocation = NULL;
    t->heap_start = NULL;
    t->heap_size = 0;
    t->heap_cursor = 0;
    t->stack_limit = NULL;
    return allocation;
}

/**
 * @brief Heap allocate.
 * @param t Thread to operate on.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
static void *heap_allocate(struct thread *t, size_t size)
{
    if (!t || !t->arena_owned || !size || size > t->heap_size)
    {
        return NULL;
    }

    size_t aligned = (size + 7) & ~(size_t)7;
    if (aligned < size || aligned > t->heap_size)
    {
        return NULL;
    }

    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        struct heap_block *b = &heap_blocks[i];
        if (!owns_block(b, t) || b->allocated || b->size < aligned)
        {
            continue;
        }

        size_t remainder = b->size - aligned;
        if (remainder >= 8)
        {
            struct heap_block *split = free_block();
            if (split)
            {
                *split = (struct heap_block){.owner = t, .owner_id = t->id, .start = b->start + aligned, .size = remainder};
                b->size = aligned;
            }
        }

        b->requested = size;
        b->allocated = true;
        heap_charge(t, size);
        return (void *)b->start;
    }

    if (aligned > t->heap_size - t->heap_cursor)
    {
        return NULL;
    }

    struct heap_block *b = free_block();
    if (!b)
    {
        return NULL;
    }

    uintptr_t start = (uintptr_t)t->heap_start + t->heap_cursor;
    *b = (struct heap_block){.owner = t, .owner_id = t->id, .start = start, .size = aligned, .requested = size, .allocated = true};
    t->heap_cursor += aligned;
    heap_charge(t, size);
    return (void *)start;
}

/**
 * @brief Implement free in privileged kernel context.
 * @param memory Memory supplied by the caller.
 * @returns None.
 */
static void kernel_free_impl(void *memory)
{
    if (memory == NULL)
    {
        return;
    }

    uint32_t heap_lock = arch_heap_lock();
    uint32_t lock = arch_lock();
    struct thread *t = self();
    struct thread *owner = process_owner(t);
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        struct heap_block *b = &heap_blocks[i];
        if (b->owner && b->allocated && b->start == (uintptr_t)memory)
        {
            if (owner && owns_block(b, t))
            {
                heap_free_block(owner, memory);
            }

            else
            {
                arch_unlock(lock);
                arch_heap_unlock(heap_lock);
                kernel_message_text_impl("heap", SEVERITY_WARNING, "free rejected: allocation belongs to another process");
                return;
            }

            arch_unlock(lock);
            arch_heap_unlock(heap_lock);
            return;
        }
    }

    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    kernel_message_text_impl("heap", SEVERITY_WARNING, "free rejected: invalid allocation");
}

/**
 * @brief Free ended stacks.
 * @returns None.
 */
static void free_ended_stacks(void)
{
    void *freed[KERNEL_MAX_PROCESSES];
    unsigned count = 0;
    uint32_t heap_lock = arch_heap_lock();
    uint32_t lock = arch_lock();
    for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
    {
        struct thread *t = &threads[slot];
        if (!t->process_owner && t->state == PROCESS_UNUSED && !t->on_core && t->thread_stack_allocation)
        {
            freed[count++] = t->thread_stack_allocation;
            thread_stack_bytes -= t->stack_size;
            heap_stack_bytes -= t->stack_size;
            heap_used -= t->stack_size;
            t->thread_stack_allocation = NULL;
            t->stack_limit = NULL;
            t->arena = NULL;
            t->heap_start = NULL;
            t->heap_size = 0;
        }
    }

    for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->process_owner && t->state == PROCESS_UNUSED && !t->on_core && t->arena_owned)
        {
            bool children_live = false;
            for (unsigned child = 0; child < KERNEL_MAX_PROCESSES; child++)
            {
                struct thread *c = &threads[child];
                if (!c->process_owner && c->process_id == t->process_id &&
                    (c->on_core || c->state != PROCESS_UNUSED || c->thread_stack_allocation))
                {
                    children_live = true;
                    break;
                }
            }

            if (!children_live)
            {
                freed[count++] = heap_release(t);
            }
        }
    }

    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    for (unsigned i = 0; i < count; i++)
    {
        free(freed[i]);
    }
}

/**
 * @brief Implement malloc in privileged kernel context.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
static void *kernel_malloc_impl(size_t size)
{
    free_ended_stacks();
    uint32_t heap_lock = arch_heap_lock();
    uint32_t lock = arch_lock();
    void *memory = heap_allocate(process_owner(self()), size);
    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    return memory;
}

/**
 * @brief Implement heap info in privileged kernel context.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
static void kernel_heap_info_impl(struct heap_info *info)
{
    free_ended_stacks();

    uint32_t lock = arch_lock();
    info->used = heap_used;
    info->peak = heap_peak;
    info->stacks = heap_stack_bytes;
    info->thread_stack_bytes = thread_stack_bytes;
    info->arena_bytes = arena_bytes;
    sample_kernel_stack(arch_core());
    info->kernel_stack_size = 0;
    info->kernel_stack_peak = 0;
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        uint32_t size; // Size.
        uint32_t used; // Used.
        arch_kernel_stack_info(core, &size, &used);
        info->kernel_stack_size += size;
        info->kernel_stack_peak += kernel_stack_peak[core];
    }

    arch_unlock(lock);
    info->dmesg_bytes = sizeof dmesg_ring_buffer;
    info->arena_size = KERNEL_ARENA_SIZE;
    info->shared_size = KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE;
    info->size = KERNEL_MAX_PROCESSES * KERNEL_ARENA_SIZE;
}

/**
 * @brief Available process.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct thread *available_process(void)
{
    for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->state == PROCESS_UNUSED && !t->on_core && !t->arena_owned && !t->thread_stack_allocation)
        {
            return t;
        }
    }

    return NULL;
}

/**
 * @brief Thread spawn impl.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Result of the operation.
 */
static uint32_t thread_spawn_impl(const char *name, process_entry_t entry, void *arg, size_t stack_size)
{
    struct thread *caller = self();
    struct thread *owner = process_owner(caller);
    if (!owner || owner->cancel_requested || owner->state == PROCESS_EXITING || !name || !entry ||
        !arch_flash_contains((uintptr_t)entry, 1) ||
        (arg && !process_readable(caller, (uintptr_t)arg, 1)))
    {
        return 0;
    }

    if (stack_size < MIN_STACK_SIZE)
    {
        stack_size = MIN_STACK_SIZE;
    }

    if (stack_size > KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD)
    {
        return 0;
    }

    stack_size = (stack_size + 31) & ~(size_t)31;
    if (stack_size > KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD)
    {
        return 0;
    }

    free_ended_stacks();
    uint32_t heap_lock = arch_heap_lock();
    uint32_t lock = arch_lock();
    struct thread *available = available_process();
    if (!available)
    {
        arch_unlock(lock);
        arch_heap_unlock(heap_lock);
        return 0;
    }

    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    void *allocation = malloc(stack_size + 2 * KERNEL_ARENA_GUARD - 1);
    if (!allocation)
    {
        return 0;
    }

    uint8_t *stack = (uint8_t *)(((uintptr_t)allocation + 2 * KERNEL_ARENA_GUARD - 1) & ~(uintptr_t)31);
    heap_lock = arch_heap_lock();
    lock = arch_lock();
    available = available_process();
    owner = process_owner(caller);
    if (!available || !owner || owner->cancel_requested || owner->state == PROCESS_EXITING)
    {
        arch_unlock(lock);
        arch_heap_unlock(heap_lock);
        free(allocation);
        return 0;
    }

    memset(stack, STACK_FILL, stack_size);
    init_thread(available, name, stack, stack_size, entry, arg);
    available->process_id = owner->process_id;
    available->parent_id = caller->id;
    available->process_owner = false;
    available->privileged = owner->privileged;
    available->arena = owner->arena;
    available->heap_start = owner->heap_start;
    available->heap_size = owner->heap_size;
    available->thread_stack_allocation = allocation;
    thread_stack_bytes += stack_size;
    heap_stack_bytes += stack_size;
    heap_used += stack_size;
    if (heap_used > heap_peak)
    {
        heap_peak = heap_used;
    }

    uint32_t id = available->id;
    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    arch_wake_cores();
    return id;
}

/**
 * @brief Create process.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @param heap_size Heap size in bytes.
 * @param id Object or scheduler identifier.
 * @param service Service supplied by the caller.
 * @returns Result of the operation.
 */
static struct thread *create_process(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size, uint32_t *id, bool service)
{
    if (id)
    {
        *id = 0;
    }

    if (name == NULL || entry == NULL)
    {
        return NULL;
    }

    if (stack_size < MIN_STACK_SIZE)
    {
        stack_size = MIN_STACK_SIZE;
    }

    if (stack_size > KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD)
    {
        return NULL;
    }

    stack_size = (stack_size + 31) & ~(size_t)31;
    if (stack_size > KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD)
    {
        return NULL;
    }

    size_t capacity = KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD - stack_size;
    if (heap_size > capacity)
    {
        return NULL;
    }

    if (heap_size)
    {
        if (heap_size > capacity - 31)
        {
            heap_size = capacity;
        }

        else
        {
            heap_size = (heap_size + 31) & ~(size_t)31;
        }
    }

    else
    {
        heap_size = capacity;
    }

    free_ended_stacks();

    // Locked while searching and filling the table: otherwise another thread
    // could claim the same slot, or a scheduler could see a slot that is only
    // half set up. A slot whose last thread is still on a core is not free
    // yet, because that thread is still using its stack.
    uint32_t heap_lock = arch_heap_lock();
    uint32_t lock = arch_lock();
    struct thread *available = available_process();
    if (!available || (self() && self()->cancel_pending))
    {
        arch_unlock(lock);
        arch_heap_unlock(heap_lock);
        return NULL;
    }

    arch_unlock(lock);
    arch_heap_unlock(heap_lock);

    // Keep allocator metadata outside the arena and its unmapped guard.
    void *allocation = malloc(KERNEL_ARENA_SIZE + 2 * KERNEL_ARENA_GUARD - 1);
    if (!allocation)
    {
        return NULL;
    }

    uint8_t *arena = (uint8_t *)(((uintptr_t)allocation + 2 * KERNEL_ARENA_GUARD - 1) & ~(uintptr_t)31);
    heap_lock = arch_heap_lock();
    lock = arch_lock();
    available = available_process();
    if (!available || (self() && self()->cancel_pending))
    {
        arch_unlock(lock);
        arch_heap_unlock(heap_lock);
        free(allocation);
        return NULL;
    }

    void *old_allocation = available->arena_owned ? heap_release(available) : NULL;
    uint8_t *stack = arena + KERNEL_ARENA_GUARD;
    memset(arena, 0, KERNEL_ARENA_SIZE);
    memset(stack, STACK_FILL, stack_size);
    init_thread(available, name, stack, stack_size, entry, arg);
    available->privileged = service;
    available->arena_owned = true;
    available->process_owner = true;
    available->process_id = available->id;
    available->arena = arena;
    available->arena_allocation = allocation;
    available->heap_start = stack + stack_size;
    available->heap_size = heap_size;
    arena_bytes += KERNEL_ARENA_SIZE;
    heap_stack_bytes += stack_size;
    heap_used += stack_size;
    if (heap_used > heap_peak)
    {
        heap_peak = heap_used;
    }

    if (id)
    {
        *id = available->id;
    }

    arch_unlock(lock);
    arch_heap_unlock(heap_lock);
    if (old_allocation)
    {
        free(old_allocation);
    }

    arch_wake_cores();
    return available;
}

/**
 * @brief Implement create in privileged kernel context.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @param heap_size Heap size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
static uint32_t process_create_impl(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size)
{
    uint32_t id;
    if (!arch_flash_contains((uintptr_t)entry, 1) ||
        (arg && !arch_flash_contains((uintptr_t)arg, 1) &&
         !range_contains((uintptr_t)shared_memory, KERNEL_SHARED_SIZE, (uintptr_t)arg, 1)))
    {
        return 0;
    }

    create_process(name, entry, arg, stack_size, heap_size, &id, false);
    return id;
}

/**
 * @brief Stack peak.
 * @param bottom Bottom supplied by the caller.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
static uint32_t stack_peak(const uint8_t *bottom, uint32_t size)
{
    uint32_t untouched = 0;                                   // Untouched.
    const uint32_t fill = (uint32_t)STACK_FILL * 0x01010101u; // Fill.
    while (untouched + sizeof fill <= size)
    {
        uint32_t word;
        memcpy(&word, bottom + untouched, sizeof word);
        if (word != fill)
        {
            break;
        }

        untouched += sizeof word;
    }

    while (untouched < size && bottom[untouched] == STACK_FILL)
    {
        untouched++;
    }

    return size - untouched;
}

/**
 * @brief Implement process info in privileged kernel context.
 * @param info Destination for a snapshot or information structure.
 * @param max Maximum entries to return.
 * @returns Result of the operation.
 */
static unsigned kernel_process_info_impl(process_info_t *info, unsigned max)
{
    const uint8_t *stack_bottom[KERNEL_MAX_PROCESS_INFO]; // Stack bottom.
    unsigned count = 0;                                   // Successful publications, or number of entries according to context.

    if (max > KERNEL_MAX_PROCESS_INFO)
    {
        max = KERNEL_MAX_PROCESS_INFO;
    }

    // Stack blocks must not be freed or reused while we scan them below.
    uint32_t heap_lock = arch_heap_lock(); // Heap lock.
    kernel_mutex_lock_impl(&heap_mutex);
    // Locked so that the whole snapshot is of one instant
    uint32_t lock = arch_lock();  // Lock.
    uint32_t now = arch_micros(); // Now.
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES + KERNEL_CORES && count < max; i++)
    {
        const struct thread *t = i < KERNEL_MAX_PROCESSES ? &threads[i] : &idle[i - KERNEL_MAX_PROCESSES];
        if (t->state == PROCESS_UNUSED || t->stack_limit == NULL)
        {
            continue;
        }

        info[count].id = t->id;
        info[count].process_id = t->process_id;
        info[count].parent_id = t->parent_id;
        copy_process_name(info[count].name_storage, t->name);
        info[count].name = info[count].name_storage;
        info[count].idle = i >= KERNEL_MAX_PROCESSES;
        info[count].state = t->state;
        info[count].running = t->on_core;
        info[count].cancel_requested = t->cancel_requested;
        info[count].core = t->last_core;
        info[count].cpu_us = t->cpu_us;
        memcpy(info[count].cpu_us_core, t->cpu_us_core, sizeof info[count].cpu_us_core);
        info[count].cpu_wait_us = 0;
        info[count].age_us = (uptime_ticks - t->created_tick) * KERNEL_TICK_MS * 1000;
        if (!info[count].idle)
        {
            info[count].cpu_wait_us = t->cpu_wait_us;
            if (t->state == PROCESS_READY && !t->on_core && t->ready_waiting)
            {
                info[count].cpu_wait_us += (uint32_t)(now - t->ready_since);
            }
        }

        if (t->on_core)
        {
            // Include the turn it is in the middle of
            uint32_t elapsed = (uint32_t)(now - t->run_start);
            info[count].cpu_us += elapsed;
            if (t->last_core >= 0 && t->last_core < KERNEL_CORES)
            {
                info[count].cpu_us_core[t->last_core] += elapsed;
            }
        }

        info[count].heap_bytes = t->heap_bytes;
        info[count].stack_size = t->stack_size;
        stack_bottom[count] = t->stack_limit;
        count++;
    }

    arch_unlock(lock);

    // Searching the stacks takes a while, so it is done after releasing the
    // scheduler lock. The heap lock keeps their blocks alive meanwhile.
    for (unsigned i = 0; i < count; i++)
    {
        info[i].stack_peak = stack_peak(stack_bottom[i], info[i].stack_size);
    }

    kernel_mutex_unlock_impl(&heap_mutex);
    arch_heap_unlock(heap_lock);
    heap_operation_end();
    return count; // Successful publications, or number of entries according to context.
}

/**
 * @brief Implement cpu info in privileged kernel context.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
static void kernel_cpu_info_impl(struct cpu_info *info)
{
    arch_cpu_info(info);
    info->cores = KERNEL_CORES;
}

/**
 * @brief Ring write.
 * @param position Cursor, byte, or message position.
 * @param data Bytes to process.
 * @param size Size in bytes.
 * @returns None.
 */
static void ring_write(uint64_t position, const void *data, size_t size)
{
    const uint8_t *bytes = data;                                // Bytes.
    size_t index = (size_t)(position % DMESG_RING_BUFFER_SIZE); // Zero-based registration index.
    for (size_t i = 0; i < size; i++)
    {
        dmesg_ring_buffer[index] = bytes[i];
        if (++index == DMESG_RING_BUFFER_SIZE)
        {
            index = 0;
        }
    }
}

/**
 * @brief Ring read.
 * @param position Cursor, byte, or message position.
 * @param data Bytes to process.
 * @param size Size in bytes.
 * @returns None.
 */
static void ring_read(uint64_t position, void *data, size_t size)
{
    uint8_t *bytes = data;                                      // Bytes.
    size_t index = (size_t)(position % DMESG_RING_BUFFER_SIZE); // Zero-based registration index.
    for (size_t i = 0; i < size; i++)
    {
        bytes[i] = dmesg_ring_buffer[index];
        if (++index == DMESG_RING_BUFFER_SIZE)
        {
            index = 0;
        }
    }
}

/**
 * @brief Length up to.
 * @param text NUL-terminated text.
 * @param limit Limit supplied by the caller.
 * @returns Result of the operation.
 */
static size_t length_up_to(const char *text, size_t limit)
{
    size_t length = 0; // Number of bytes in the editable command line.
    while (length < limit && text[length])
    {
        length++;
    }

    return length; // Number of bytes in the editable command line.
}

/**
 * @brief Implement message text in privileged kernel context.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param message NUL-terminated message.
 * @returns None.
 */
static void kernel_message_text_impl(const char *category, enum severity severity, const char *message)
{
    size_t category_length = length_up_to(category, KERNEL_MESSAGE_CATEGORY_SIZE - 1); // Number of category bytes in this packed message.
    size_t text_length = length_up_to(message, KERNEL_MESSAGE_TEXT_SIZE - 1);          // Text length.
    struct message_header header = {
        .size = (uint16_t)(sizeof header + category_length + text_length),
        .severity = (uint8_t)severity,
        .category_length = (uint8_t)category_length,
    };

    uint32_t lock = arch_lock();
    header.tick = ticks;

    // Make room, by moving the start up past as many of the oldest messages
    // as it takes
    while (dmesg_end - dmesg_start + header.size > DMESG_RING_BUFFER_SIZE)
    {
        struct message_header oldest;
        ring_read(dmesg_start, &oldest, sizeof oldest);
        dmesg_start += oldest.size;
    }

    ring_write(dmesg_end, &header, sizeof header);
    ring_write(dmesg_end + sizeof header, category, category_length);
    ring_write(dmesg_end + sizeof header + category_length, message, text_length);
    dmesg_end += header.size;

    bool boot_output = !started;
    arch_unlock(lock);
    if (boot_output)
    {
        printf("%s\n", message);
    }
}

/**
 * @brief Implement message read in privileged kernel context.
 * @param position Cursor, byte, or message position.
 * @param info Destination for a snapshot or information structure.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool kernel_message_read_impl(uint64_t *position, struct message_info *info)
{
    uint32_t lock = arch_lock();
    if (*position < dmesg_start)
    {
        *position = dmesg_start; // the message that was here has been overwritten
    }

    bool found = *position < dmesg_end;
    if (found)
    {
        struct message_header header;
        ring_read(*position, &header, sizeof header);
        size_t text_length = header.size - sizeof header - header.category_length;

        info->tick = header.tick;
        info->severity = header.severity;
        ring_read(*position + sizeof header, info->category, header.category_length);
        info->category[header.category_length] = '\0';
        ring_read(*position + sizeof header + header.category_length, info->text, text_length);
        info->text[text_length] = '\0';

        *position += header.size;
    }

    arch_unlock(lock);
    return found;
}

/**
 * @brief Implement load info in privileged kernel context.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
static void kernel_load_info_impl(struct kernel_load *info)
{
    uint32_t lock = arch_lock();
    info->ticks = ticks;
    uint32_t now = arch_micros();
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        info->idle_us[core] = idle[core].cpu_us;
        if (kernel_current[core] == &idle[core])
        {
            info->idle_us[core] += (uint32_t)(now - idle[core].run_start);
        }
    }

    arch_unlock(lock);
}

/**
 * @brief Fault reason.
 * @param t Thread to operate on.
 * @param cfsr Configurable Fault Status Register value.
 * @param address Fault address when available.
 * @param kind Fault category.
 * @returns Result of the operation.
 */
static const char *fault_reason(const struct thread *t, uint32_t cfsr, uint32_t address, unsigned kind)
{
    if (cfsr & FAULT_CFSR_DIVBYZERO)
    {
        return "Divide by Zero";
    }

    if ((cfsr & FAULT_CFSR_STKOF) ||
        ((kind == 1 || kind == 3) && (cfsr & (FAULT_CFSR_MUNSTKERR | FAULT_CFSR_MSTKERR))))
    {
        return "Stack Overflow";
    }

    if ((kind == 1 || kind == 3) && (cfsr & FAULT_CFSR_MMARVALID) && t->arena &&
        (uint32_t)(address - (uint32_t)(uintptr_t)t->arena) < KERNEL_ARENA_GUARD)
    {
        return "Stack Overflow";
    }

    if ((kind == 1 || kind == 3) && (cfsr & (FAULT_CFSR_IACCVIOL | FAULT_CFSR_DACCVIOL)))
    {
        return "Segmentation Fault";
    }

    return NULL;
}

/**
 * @brief Report process fault.
 * @param name Command or execution-context name.
 * @param id Object or scheduler identifier.
 * @param cfsr Configurable Fault Status Register value.
 * @param address Fault address when available.
 * @param pc Faulting program counter.
 * @param kind Fault category.
 * @param reason Human-readable fault reason.
 * @param visible Whether the faulting process owns the console.
 * @returns None.
 */
static void report_process_fault(const char *name, uint32_t id, uint32_t cfsr, uint32_t address, uint32_t pc, unsigned kind, const char *reason, bool visible)
{
    char message[160]; // Message.
    if (kind)
    {
        const char *fault = kind == 1 ? "MemManage" : kind == 2 ? "UsageFault"
                                                                : "HardFault";
        snprintf(message, sizeof message, "%s (pid %lu): %s CFSR=%08lx PC=%08lx addr=%08lx%s%s",
                 name, (unsigned long)id, fault, (unsigned long)cfsr, (unsigned long)pc, (unsigned long)address,
                 reason ? "; " : "", reason ? reason : "");
    }

    else
    {
        snprintf(message, sizeof message, "%s (pid %lu): memory protection fault%s%s",
                 name, (unsigned long)id, reason ? "; " : "", reason ? reason : "");
    }

    kernel_message_text_impl("process", SEVERITY_ERROR, message);
    size_t length = strlen(message); // Number of bytes in the editable command line.
    if (length + 1 < sizeof message)
    {
        message[length++] = '\n';
        message[length] = '\0';
    }

    if (visible)
    {
        console_queue(message, length);
    }
}

/**
 * @brief Handle key valid for the packed shared-value pool.
 * @param key Shared value key.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool shared_key_valid(const char *key)
{
    if (!key || !key[0])
    {
        return false;
    }

    for (size_t i = 0; i < SHARED_KEY_SIZE; i++)
    {
        unsigned char character = (unsigned char)key[i];
        if (!character)
        {
            return true;
        }

        if (character < 0x20 || character > 0x7e)
        {
            return false;
        }
    }

    return false;
}

static struct shared_region *shared_region_memory(void)
{
    return (struct shared_region *)(shared_memory + KERNEL_SHARED_REGION_OFFSET);
}

static bool shared_region_active(struct shared_region *region)
{
    return region == shared_region_memory() && region_state.owner != 0;
}

static bool shared_region_owner(struct thread *t)
{
    return t && t->process_id && t->process_id == region_state.owner;
}

static void release_shared_region_locked(void)
{
    if (!region_state.owner)
    {
        return;
    }

    region_state.owner = 0;
    region_state.name[0] = '\0';
    struct shared_region *region = shared_region_memory();
    __atomic_store_n(&region->active, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&region->generation, ++region_state.generation, __ATOMIC_RELEASE);
}

static struct shared_region *shared_region_claim_impl(const char *name, uint32_t width, uint32_t height)
{
    struct thread *t = self();
    if (!t || !t->process_id || !shared_key_valid(name) || !width || !height ||
        width > SHARED_REGION_MAX_WIDTH || height > SHARED_REGION_MAX_HEIGHT)
    {
        return NULL;
    }

    uint32_t stride = ((width * 2 + 31) / 32) * 32;
    if (stride * height > SHARED_REGION_CAPACITY)
    {
        return NULL;
    }

    uint32_t lock = arch_lock();
    if (region_state.owner)
    {
        bool same = region_state.owner == t->process_id && strcmp(region_state.name, name) == 0 &&
                    region_state.width == width && region_state.height == height;
        arch_unlock(lock);
        return same ? shared_region_memory() : NULL;
    }

    struct shared_region *region = shared_region_memory();
    region->width = width;
    region->height = height;
    region->stride = stride;
    region->format = SHARED_REGION_RGB565;
    __atomic_store_n(&region->frames, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&region->brightness, 255, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < SHARED_REGION_TILE_WORDS; i++)
    {
        __atomic_store_n(&region->dirty[i], 0, __ATOMIC_RELEASE);
    }

    __atomic_store_n(&region->generation, ++region_state.generation, __ATOMIC_RELEASE);
    __atomic_store_n(&region->active, 1, __ATOMIC_RELEASE);
    strcpy(region_state.name, name);
    region_state.owner = t->process_id;
    region_state.width = width;
    region_state.height = height;
    arch_unlock(lock);
    return region;
}

static struct shared_region *shared_region_lookup_impl(const char *name)
{
    if (!shared_key_valid(name))
    {
        return NULL;
    }

    uint32_t lock = arch_lock();
    bool found = region_state.owner && strcmp(region_state.name, name) == 0;
    arch_unlock(lock);
    return found ? shared_region_memory() : NULL;
}

static bool shared_region_release_impl(struct shared_region *region)
{
    uint32_t lock = arch_lock();
    if (!shared_region_active(region) || !shared_region_owner(self()))
    {
        arch_unlock(lock);
        return false;
    }

    release_shared_region_locked();
    arch_unlock(lock);
    return true;
}

static uint32_t kernel_spi_dma_open_impl(unsigned bus)
{
    struct thread *caller = self();
    if (bus >= 2 || !caller || !caller->process_id)
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    if (spi_dma[bus].owner || !arch_spi_dma_open(bus))
    {
        arch_unlock(lock);
        return 0;
    }

    spi_dma[bus].owner = caller->process_id;
    spi_dma[bus].active = false;
    spi_dma[bus].waiter = NULL;
    spi_dma[bus].signal.count = 0;
    arch_unlock(lock);
    return bus + 1;
}

static unsigned kernel_spi_dma_write_impl(uint32_t handle, const uint16_t *data, size_t pixels)
{
    struct thread *caller = self();
    if (handle < 1 || handle > 2 || !caller || !caller->process_id)
    {
        return 2;
    }

    unsigned bus = handle - 1;
    uint32_t lock = arch_lock();
    if (spi_dma[bus].owner != caller->process_id)
    {
        arch_unlock(lock);
        return 2;
    }

    if (caller->cancel_requested)
    {
        if (spi_dma[bus].active && spi_dma[bus].waiter == caller)
        {
            arch_spi_dma_close(bus);
            spi_dma[bus].owner = 0;
            spi_dma[bus].active = false;
            spi_dma[bus].waiter = NULL;
            spi_dma[bus].signal.count = 0;
        }

        arch_unlock(lock);
        return 2;
    }

    if (!spi_dma[bus].active)
    {
        if (!data || (uintptr_t)data % 2 || !pixels || pixels > 0x0fffffffu || !process_readable(caller, (uintptr_t)data, pixels * 2))
        {
            arch_unlock(lock);
            return 2;
        }

        spi_dma[bus].signal.count = 0;
        if (!arch_spi_dma_start(bus, data, pixels))
        {
            arch_unlock(lock);
            return 2;
        }

        spi_dma[bus].active = true;
        spi_dma[bus].waiter = caller;
    }

    else if (spi_dma[bus].waiter != caller)
    {
        arch_unlock(lock);
        return 2;
    }

    arch_unlock(lock);
    unsigned result = syscall_semaphore_wait(&spi_dma[bus].signal, true);
    if (result == 1)
    {
        lock = arch_lock();
        if (spi_dma[bus].owner == caller->process_id && spi_dma[bus].waiter == caller)
        {
            spi_dma[bus].active = false;
            spi_dma[bus].waiter = NULL;
        }

        arch_unlock(lock);
    }

    else if (result == 2)
    {
        lock = arch_lock();
        if (spi_dma[bus].owner == caller->process_id && spi_dma[bus].waiter == caller && spi_dma[bus].active)
        {
            arch_spi_dma_close(bus);
            spi_dma[bus].owner = 0;
            spi_dma[bus].active = false;
            spi_dma[bus].waiter = NULL;
            spi_dma[bus].signal.count = 0;
        }

        arch_unlock(lock);
    }

    return result;
}

static bool kernel_spi_dma_close_impl(uint32_t handle)
{
    struct thread *caller = self();
    if (handle < 1 || handle > 2 || !caller || !caller->process_id)
    {
        return false;
    }

    unsigned bus = handle - 1;
    uint32_t lock = arch_lock();
    if (spi_dma[bus].owner != caller->process_id)
    {
        arch_unlock(lock);
        return false;
    }

    arch_spi_dma_close(bus);
    spi_dma[bus].owner = 0;
    spi_dma[bus].active = false;
    spi_dma[bus].waiter = NULL;
    spi_dma[bus].signal.count = 0;
    bool woke = wake_waiters(&spi_dma[bus].signal);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    return true;
}

/**
 * @brief Handle entry size for the packed shared-value pool.
 * @param entry Entry function.
 * @returns Packed header plus reserved payload size.
 */
static size_t shared_entry_size(const struct shared_memory_value *entry)
{
    return SHARED_VALUE_HEADER_SIZE + entry->max_len;
}

/**
 * @brief Handle entry at for the packed shared-value pool.
 * @param offset Offset supplied by the caller.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct shared_memory_value *shared_entry_at(size_t offset)
{
    return (struct shared_memory_value *)(shared_pool + offset);
}

/**
 * @brief Return the mapped cache entry for a dictionary index.
 * @param index Dictionary index.
 * @returns Stable mapped shared view.
 */
static struct shared_view *shared_cache_at(uint32_t index)
{
    return (struct shared_view *)(shared_memory + KERNEL_SHARED_SIZE + shared_cache_offsets[index]);
}

/**
 * @brief Round a cache payload to an aligned boundary.
 * @param size Payload capacity.
 * @returns Aligned cache payload size.
 */
static size_t shared_cache_size(size_t size)
{
    return SHARED_VIEW_HEADER_SIZE + ((size + 7) & ~(size_t)7);
}

/**
 * @brief Handle find for the packed shared-value pool.
 * @param key Shared value key.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct shared_memory_value *shared_find(const char *key)
{
    size_t offset = 0; // Offset.
    while (offset < shared_pool_used)
    {
        struct shared_memory_value *entry = shared_entry_at(offset);
        if (strcmp(entry->key, key) == 0)
        {
            return entry;
        }

        offset += shared_entry_size(entry);
    }

    return NULL;
}

/**
 * @brief Handle at index for the packed shared-value pool.
 * @param index Zero-based index.
 * @returns Matching pointer, or NULL when unavailable.
 */
static struct shared_memory_value *shared_at_index(uint32_t index)
{
    size_t offset = 0; // Offset.
    for (uint32_t i = 0; offset < shared_pool_used; i++)
    {
        struct shared_memory_value *entry = shared_entry_at(offset);
        if (i == index)
        {
            return entry;
        }

        offset += shared_entry_size(entry);
    }

    return NULL;
}

/**
 * @brief Handle register impl for the packed shared-value pool.
 * @param key Shared value key.
 * @param type Shared value type.
 * @param max_len Registered maximum payload length.
 * @returns Status code describing the result.
 */
static enum shared_status shared_register_impl(const char *key, enum shared_type type, size_t max_len)
{
    if (!shared_key_valid(key) || type < SHARED_TYPE_BOOL || type > SHARED_TYPE_BYTES)
    {
        return SHARED_INVALID;
    }

    size_t fixed = shared_type_size(type); // Fixed.
    if (fixed)
    {
        if (max_len && max_len != fixed)
        {
            return SHARED_TYPE_MISMATCH;
        }

        max_len = fixed;
    }

    else if (!max_len || max_len > SHARED_VALUE_MAX_SIZE)
    {
        return SHARED_TOO_LARGE;
    }

    uint32_t lock = arch_lock();                          // Lock.
    struct shared_memory_value *entry = shared_find(key); // Function executed when the process or thread starts.
    if (entry)
    {
        enum shared_status status = entry->type == type && entry->max_len == max_len ? SHARED_OK : SHARED_EXISTS;
        arch_unlock(lock);
        return status;
    }

    size_t size = SHARED_VALUE_HEADER_SIZE + max_len; // Size in bytes.
    size_t cache_size = shared_cache_size(max_len);
    if (size > sizeof shared_pool - shared_pool_used || cache_size > SHARED_POOL_SIZE - shared_cache_used || shared_pool_count > UINT8_MAX)
    {
        arch_unlock(lock);
        return SHARED_FULL;
    }

    entry = shared_entry_at(shared_pool_used);
    memset(entry, 0, size);
    struct shared_view *view = (struct shared_view *)(shared_memory + KERNEL_SHARED_SIZE + shared_cache_used);
    memset(view, 0, cache_size);
    view->type = type;
    view->max_len = (uint32_t)max_len;
    shared_cache_offsets[shared_pool_count] = (uint32_t)shared_cache_used;
    shared_cache_used += cache_size;
    size_t length = strlen(key); // Number of bytes in the editable command line.
    memcpy(entry->key, key, length + 1);
    entry->type = (uint8_t)type;
    entry->max_len = (uint16_t)max_len;
    entry->index = (uint8_t)shared_pool_count;
    shared_pool_used += size;
    shared_pool_count++;
    arch_unlock(lock);
    return SHARED_OK; // Shared dictionary result: ok.
}

/**
 * @brief Handle publish impl for the packed shared-value pool.
 * @param key Shared value key.
 * @param value Value to publish or assign.
 * @param len Payload length in bytes.
 * @returns Status code describing the result.
 */
static enum shared_status shared_publish_impl(const char *key, const void *value, size_t len)
{
    if (!shared_key_valid(key) || (len && !value))
    {
        return SHARED_INVALID;
    }

    if (len > SHARED_VALUE_MAX_SIZE)
    {
        return SHARED_TOO_LARGE;
    }

    uint32_t lock = arch_lock();                          // Lock.
    struct shared_memory_value *entry = shared_find(key); // Function executed when the process or thread starts.
    if (!entry)
    {
        arch_unlock(lock);
        return SHARED_NOT_FOUND;
    }

    size_t fixed = shared_type_size((enum shared_type)entry->type); // Fixed.
    if ((fixed && len != fixed) || (!fixed && len > entry->max_len))
    {
        arch_unlock(lock);
        return fixed ? SHARED_TYPE_MISMATCH : SHARED_TOO_LARGE;
    }

    if (len)
    {
        memcpy(entry->value, value, len);
    }

    entry->len = (uint16_t)len;
    entry->timestamp = uptime_ticks * KERNEL_TICK_MS * 1000;
    if (entry->count < UINT32_MAX)
    {
        entry->count++;
    }

    struct shared_view *view = shared_cache_at(entry->index);
    uint32_t sequence = __atomic_load_n(&view->sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&view->sequence, sequence + 1, __ATOMIC_SEQ_CST);
    if (len)
    {
        memcpy(view->value, value, len);
    }

    view->len = (uint32_t)len;
    view->count = entry->count;
    view->timestamp = entry->timestamp;
    __atomic_store_n(&view->sequence, sequence + 2, __ATOMIC_RELEASE);

    arch_unlock(lock);
    return SHARED_OK; // Shared dictionary result: ok.
}

/**
 * @brief Handle copy for the packed shared-value pool.
 * @param entry Entry function.
 * @param out Destination populated on success.
 * @param capacity Destination capacity in bytes.
 * @returns Status code describing the result.
 */
static enum shared_status shared_copy(const struct shared_memory_value *entry, struct shared_memory_value *out, size_t capacity)
{
    if (!entry)
    {
        return SHARED_NOT_FOUND;
    }

    if (!out)
    {
        return SHARED_INVALID;
    }

    if (capacity < SHARED_VALUE_HEADER_SIZE)
    {
        return SHARED_TOO_SMALL;
    }

    memcpy(out, entry, SHARED_VALUE_HEADER_SIZE);
    if (capacity - SHARED_VALUE_HEADER_SIZE < entry->len)
    {
        return SHARED_TOO_SMALL;
    }

    if (entry->len)
    {
        memcpy(out->value, entry->value, entry->len);
    }

    else if (shared_type_size((enum shared_type)entry->type) &&
             capacity - SHARED_VALUE_HEADER_SIZE >= entry->max_len)
    {
        memcpy(out->value, entry->value, entry->max_len);
    }

    return SHARED_OK; // Shared dictionary result: ok.
}

/**
 * @brief Handle read impl for the packed shared-value pool.
 * @param key Shared value key.
 * @param out Destination populated on success.
 * @param capacity Destination capacity in bytes.
 * @returns Status code describing the result.
 */
static enum shared_status shared_read_impl(const char *key, struct shared_memory_value *out, size_t capacity)
{
    if (!shared_key_valid(key))
    {
        return SHARED_INVALID;
    }

    uint32_t lock = arch_lock();                                              // Lock.
    enum shared_status status = shared_copy(shared_find(key), out, capacity); // Status.
    arch_unlock(lock);
    return status;
}

/**
 * @brief Resolve a registered key to its stable mapped shared view.
 * @param key Shared value key.
 * @returns Stable view pointer, or NULL when invalid or unregistered.
 */
static const struct shared_view *shared_lookup_impl(const char *key)
{
    if (!shared_key_valid(key))
    {
        return NULL;
    }

    uint32_t lock = arch_lock();
    struct shared_memory_value *entry = shared_find(key);
    const struct shared_view *view = entry ? shared_cache_at(entry->index) : NULL;
    arch_unlock(lock);
    return view;
}

/**
 * @brief Handle snapshot impl for the packed shared-value pool.
 * @param index Zero-based index.
 * @param out Destination populated on success.
 * @param capacity Destination capacity in bytes.
 * @returns Status code describing the result.
 */
static enum shared_status shared_snapshot_impl(uint32_t index, struct shared_memory_value *out, size_t capacity)
{
    uint32_t lock = arch_lock();                                                    // Lock.
    enum shared_status status = shared_copy(shared_at_index(index), out, capacity); // Status.
    arch_unlock(lock);
    return status;
}

/**
 * @brief Handle info impl for the packed shared-value pool.
 * @param info Destination for a snapshot or information structure.
 * @returns Status code describing the result.
 */
static enum shared_status shared_info_impl(struct shared_pool_info *info)
{
    if (!info)
    {
        return SHARED_INVALID;
    }

    uint32_t lock = arch_lock(); // Lock.
    *info = (struct shared_pool_info){
        .capacity = SHARED_POOL_SIZE,
        .used = shared_pool_used,
        .count = shared_pool_count,
        .now_us = uptime_ticks * KERNEL_TICK_MS * 1000,
    };
    arch_unlock(lock);
    return SHARED_OK;
}

/**
 * @brief Console queue.
 * @param text NUL-terminated text.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
static size_t console_queue(const char *text, size_t size)
{
    size_t queued = 0;           // Queued.
    uint32_t lock = arch_lock(); // Lock.
    while (queued < size)
    {
        size_t next = (console_tail + 1) % sizeof console_output;
        if (next == console_head)
        {
            break;
        }

        console_output[console_tail] = text[queued++];
        console_tail = next;
    }

    arch_unlock(lock);
    return queued;
}

/**
 * @brief Drain queued process output from a kernel-owned buffer.
 * @returns None.
 */
static __attribute__((noinline)) void kernel_console_drain_impl(void)
{
    char output[256]; // Output.
    for (unsigned pass = 0; pass < sizeof console_output / sizeof output; pass++)
    {
        uint32_t lock = arch_lock();
        size_t length = 0;
        while (console_head != console_tail && length < sizeof output)
        {
            output[length++] = console_output[console_head];
            console_head = (console_head + 1) % sizeof console_output;
        }

        arch_unlock(lock);
        if (!length)
        {
            return;
        }

        fwrite(output, 1, length, stdout);
    }
}

/**
 * @brief Validate and execute a system call in privileged context.
 * @param number Number supplied by the caller.
 * @param a A supplied by the caller.
 * @param b B supplied by the caller.
 * @param c C supplied by the caller.
 * @returns Result of the operation.
 */
static uintptr_t kernel_syscall(enum kernel_syscall number, uintptr_t a, uintptr_t b, uintptr_t c)
{
    struct thread *caller = self(); // Caller.
    switch (number)
    {
    case KERNEL_SYSCALL_CREATE:
        if (a && process_writable(caller, a, sizeof(struct process_create_args)))
        {
            const struct process_create_args *args = (const struct process_create_args *)a;
            if (process_string(caller, args->name, KERNEL_PROCESS_NAME_SIZE, false) &&
                arch_flash_contains((uintptr_t)args->entry, 1) &&
                (!args->arg || arch_flash_contains((uintptr_t)args->arg, 1) ||
                 range_contains((uintptr_t)shared_memory, KERNEL_SHARED_SIZE, (uintptr_t)args->arg, 1)))
            {
                return process_create_impl(args->name, args->entry, args->arg, args->stack_size, args->heap_size);
            }
        }

        break;

    case KERNEL_SYSCALL_EXIT:
        process_exit_impl();
        break;

    case KERNEL_SYSCALL_KILL:
        return process_kill_impl(a);

    case KERNEL_SYSCALL_CANCEL:
        return process_cancel_impl(a);

    case KERNEL_SYSCALL_CANCELLED:
        return process_cancelled_impl();

    case KERNEL_SYSCALL_CANCEL_REQUESTED:
        return process_cancel_requested_impl(a);

    case KERNEL_SYSCALL_EXISTS:
        return process_exists_impl(a);

    case KERNEL_SYSCALL_PROCESS_EXIT_REASON:
        return process_exit_reason_impl(a);

    case KERNEL_SYSCALL_PROCESS_EXIT_CODE:
        process_exit_code_impl((int)a);
        break;

    case KERNEL_SYSCALL_CURRENT_ID:
        return process_current_id_impl();

    case KERNEL_SYSCALL_THREAD_CURRENT_ID:
        return caller && caller->process_id ? caller->id : 0;

    case KERNEL_SYSCALL_THREAD_SPAWN:
        if (a && process_writable(caller, a, sizeof(struct thread_spawn_args)))
        {
            const struct thread_spawn_args *args = (const struct thread_spawn_args *)a;
            if (process_string(caller, args->name, KERNEL_PROCESS_NAME_SIZE, false) &&
                arch_flash_contains((uintptr_t)args->entry, 1) &&
                (!args->arg || process_readable(caller, (uintptr_t)args->arg, 1)))
            {
                return thread_spawn_impl(args->name, args->entry, args->arg, args->stack_size);
            }
        }

        return 0;

    case KERNEL_SYSCALL_IS_IDLE:
        return kernel_is_idle_impl(a);

    case KERNEL_SYSCALL_SERVICE:
        return kernel_process_service(a);

    case KERNEL_SYSCALL_YIELD:
        arch_pend_switch();
        break;

    case KERNEL_SYSCALL_SLEEP:
        thread_sleep_impl(a);
        break;

    case KERNEL_SYSCALL_MUTEX_LOCK:
        if (!a || !process_writable(caller, a, sizeof(struct kernel_mutex)))
        {
            return 2;
        }

        return syscall_mutex_lock((struct kernel_mutex *)a, false);

    case KERNEL_SYSCALL_MUTEX_TRY_LOCK:
        return a && process_writable(caller, a, sizeof(struct kernel_mutex)) &&
               kernel_mutex_try_lock_impl((struct kernel_mutex *)a);

    case KERNEL_SYSCALL_MUTEX_LOCK_CANCELABLE:
        if (!a || !process_writable(caller, a, sizeof(struct kernel_mutex)))
        {
            return 2;
        }

        if (syscall_mutex_lock((struct kernel_mutex *)a, true))
        {
            return ((struct kernel_mutex *)a)->owner == self() ? 1 : 2;
        }

        return 0;

    case KERNEL_SYSCALL_MUTEX_UNLOCK:
        if (a && process_writable(caller, a, sizeof(struct kernel_mutex)))
        {
            kernel_mutex_unlock_impl((struct kernel_mutex *)a);
        }

        break;

    case KERNEL_SYSCALL_BUS_LOCK:
        return kernel_bus_lock_impl((enum kernel_bus)a, b);

    case KERNEL_SYSCALL_BUS_TRY_LOCK:
        return kernel_bus_try_lock_impl((enum kernel_bus)a, b);

    case KERNEL_SYSCALL_BUS_UNLOCK:
        return kernel_bus_unlock_impl((enum kernel_bus)a, b);

    case KERNEL_SYSCALL_SEMAPHORE_WAIT:
    case KERNEL_SYSCALL_SEMAPHORE_WAIT_CANCELABLE:
        if (a && process_writable(caller, a, sizeof(struct kernel_semaphore)))
        {
            return syscall_semaphore_wait((struct kernel_semaphore *)a, number == KERNEL_SYSCALL_SEMAPHORE_WAIT_CANCELABLE);
        }

        return 2;

    case KERNEL_SYSCALL_SEMAPHORE_TRY_WAIT:
        return a && process_writable(caller, a, sizeof(struct kernel_semaphore)) &&
               kernel_semaphore_try_wait_impl((struct kernel_semaphore *)a);

    case KERNEL_SYSCALL_SEMAPHORE_SIGNAL:
        if (a && process_writable(caller, a, sizeof(struct kernel_semaphore)))
        {
            kernel_semaphore_signal_impl((struct kernel_semaphore *)a);
        }

        break;

    case KERNEL_SYSCALL_PROCESS_INFO:
        if (a)
        {
            if (b > KERNEL_MAX_PROCESS_INFO)
            {
                b = KERNEL_MAX_PROCESS_INFO;
            }

            if (process_writable(caller, a, b * sizeof(process_info_t)))
            {
                return kernel_process_info_impl((process_info_t *)a, b);
            }
        }

        break;

    case KERNEL_SYSCALL_MALLOC:
        return (uintptr_t)kernel_malloc_impl(a);

    case KERNEL_SYSCALL_FREE:
        kernel_free_impl((void *)a);
        break;

    case KERNEL_SYSCALL_HEAP_INFO:
        if (a && process_writable(caller, a, sizeof(struct heap_info)))
        {
            kernel_heap_info_impl((struct heap_info *)a);
        }

        break;

    case KERNEL_SYSCALL_CPU_INFO:
        if (a && process_writable(caller, a, sizeof(struct cpu_info)))
        {
            kernel_cpu_info_impl((struct cpu_info *)a);
        }

        break;

    case KERNEL_SYSCALL_MESSAGE_TEXT:
        if (a && c && process_string(caller, (const char *)a, KERNEL_MESSAGE_CATEGORY_SIZE, false) &&
            process_string(caller, (const char *)c, KERNEL_MESSAGE_TEXT_SIZE, false))
        {
            kernel_message_text_impl((const char *)a, (enum severity)b, (const char *)c);
        }

        break;

    case KERNEL_SYSCALL_MESSAGE_READ:
        if (a && b && process_writable(caller, a, sizeof(uint64_t)) &&
            process_writable(caller, b, sizeof(struct message_info)))
        {
            return kernel_message_read_impl((uint64_t *)a, (struct message_info *)b);
        }

        break;

    case KERNEL_SYSCALL_TICKS:
        return ticks;

    case KERNEL_SYSCALL_LOAD_INFO:
        if (a && process_writable(caller, a, sizeof(struct kernel_load)))
        {
            kernel_load_info_impl((struct kernel_load *)a);
        }

        break;

    case KERNEL_SYSCALL_STARTED:
        return started;

    case KERNEL_SYSCALL_SHARED_MEMORY:
        if (a && !process_writable(caller, a, sizeof(size_t)))
        {
            break;
        }

        if (a)
        {
            *(size_t *)a = KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE;
        }

        return (uintptr_t)(shared_memory + KERNEL_SHARED_RESERVED_SIZE);

    case KERNEL_SYSCALL_SHARED_REGISTER:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false))
        {
            return shared_register_impl((const char *)a, (enum shared_type)b, c);
        }

        return SHARED_INVALID;

    case KERNEL_SYSCALL_SHARED_PUBLISH:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false) &&
            (!c || (b && c <= SHARED_VALUE_MAX_SIZE && process_readable(caller, b, c))))
        {
            return shared_publish_impl((const char *)a, (const void *)b, c);
        }

        return c > SHARED_VALUE_MAX_SIZE ? SHARED_TOO_LARGE : SHARED_INVALID;

    case KERNEL_SYSCALL_SHARED_READ:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false) &&
            b && c >= SHARED_VALUE_HEADER_SIZE &&
            process_writable(caller, b, c > SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE ? SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE : c))
        {
            return shared_read_impl((const char *)a, (struct shared_memory_value *)b, c);
        }

        return b && c < SHARED_VALUE_HEADER_SIZE ? SHARED_TOO_SMALL : SHARED_INVALID;

    case KERNEL_SYSCALL_GPIO_PULLS:
        return arch_gpio_pulls(a, b, c);

    case KERNEL_SYSCALL_GPIO_CONFIG:
        return arch_gpio_config(a, b, c);

    case KERNEL_SYSCALL_VFS:
    {
        struct vfs_access access = {caller, vfs_readable, vfs_writable};
        return vfs_syscall(&access, (enum vfs_operation)a, b);
    }

    case KERNEL_SYSCALL_SHARED_SNAPSHOT:
        if (b && c >= SHARED_VALUE_HEADER_SIZE &&
            process_writable(caller, b, c > SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE ? SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE : c))
        {
            return shared_snapshot_impl((uint32_t)a, (struct shared_memory_value *)b, c);
        }

        return b && c < SHARED_VALUE_HEADER_SIZE ? SHARED_TOO_SMALL : SHARED_INVALID;

    case KERNEL_SYSCALL_SHARED_COUNT:
        return shared_count();

    case KERNEL_SYSCALL_SHARED_INFO:
        if (a && process_writable(caller, a, sizeof(struct shared_pool_info)))
        {
            return shared_info_impl((struct shared_pool_info *)a);
        }

        return SHARED_INVALID;

    case KERNEL_SYSCALL_SHARED_LOOKUP:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false))
        {
            return (uintptr_t)shared_lookup_impl((const char *)a);
        }

        return 0;

    case KERNEL_SYSCALL_SHARED_REGION_CLAIM:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false))
        {
            return (uintptr_t)shared_region_claim_impl((const char *)a, b, c);
        }

        return 0;

    case KERNEL_SYSCALL_SHARED_REGION_LOOKUP:
        if (a && process_string(caller, (const char *)a, SHARED_KEY_SIZE, false))
        {
            return (uintptr_t)shared_region_lookup_impl((const char *)a);
        }

        return 0;

    case KERNEL_SYSCALL_SHARED_REGION_RELEASE:
        return shared_region_release_impl((struct shared_region *)a);

    case KERNEL_SYSCALL_STORAGE_GET:
        return (uintptr_t)(process_owner(caller) ? process_owner(caller)->storage : NULL);

    case KERNEL_SYSCALL_STORAGE_SET:
        if (process_owner(caller) && (!a || process_writable(caller, a, 1)))
        {
            process_owner(caller)->storage = (void *)a;
        }

        break;

    case KERNEL_SYSCALL_CONSOLE_WRITE:
        if (a && b && b <= 512 && process_string(caller, (const char *)a, b, false))
        {
            return console_queue((const char *)a, b);
        }

        kernel_message_text_impl("console", SEVERITY_ERROR, "invalid process output buffer");
        if (caller && !caller->privileged)
        {
            kernel_process_fault();
        }

        return CONSOLE_INVALID;

    case KERNEL_SYSCALL_USBBOOT:
        arch_usbboot();
        break;

    case KERNEL_SYSCALL_ALARM_CREATE:
        return kernel_alarm_create_impl(a);

    case KERNEL_SYSCALL_ALARM_WAIT:
        return kernel_alarm_wait_impl(a);

    case KERNEL_SYSCALL_ALARM_CANCEL:
        return kernel_alarm_cancel_impl(a);

    case KERNEL_SYSCALL_PIO_OPEN:
        if (a && process_writable(caller, a, sizeof(struct kernel_pio_config)))
        {
            return kernel_pio_open_impl((const struct kernel_pio_config *)a);
        }

        return 0;

    case KERNEL_SYSCALL_PIO_READ:
        if (b && process_writable(caller, b, sizeof(uint32_t)))
        {
            return kernel_pio_read_impl(a, (uint32_t *)b);
        }

        return false;

    case KERNEL_SYSCALL_PIO_CLOSE:
        return kernel_pio_close_impl(a);

    case KERNEL_SYSCALL_SPI_INIT:
        return arch_spi_init(a, b);

    case KERNEL_SYSCALL_SPI_DEINIT:
        return arch_spi_deinit(a);

    case KERNEL_SYSCALL_SPI_SET_BAUDRATE:
        return arch_spi_set_baudrate(a, b);

    case KERNEL_SYSCALL_SPI_GET_BAUDRATE:
        return arch_spi_get_baudrate(a);

    case KERNEL_SYSCALL_SPI_DMA_OPEN:
        return kernel_spi_dma_open_impl(a);

    case KERNEL_SYSCALL_SPI_DMA_WRITE:
        return kernel_spi_dma_write_impl(a, (const uint16_t *)b, c);

    case KERNEL_SYSCALL_SPI_DMA_CLOSE:
        return kernel_spi_dma_close_impl(a);

    case KERNEL_SYSCALL_I2C_INIT:
        return arch_i2c_init(a, b);

    case KERNEL_SYSCALL_GPIO_IRQ_OPEN:
        return kernel_gpio_irq_open_impl(a, b);

    case KERNEL_SYSCALL_GPIO_IRQ_WAIT:
        return kernel_gpio_irq_wait_impl(a, b);

    case KERNEL_SYSCALL_GPIO_IRQ_CLOSE:
        return kernel_gpio_irq_close_impl(a);

    default:
        kernel_message_text_impl("syscall", SEVERITY_WARNING, "unknown syscall");
        break;
    }

    return 0; // 0.
}

uint32_t kernel_pio_open(const struct kernel_pio_config *config)
{
    return arch_privileged() ? kernel_pio_open_impl(config) : CALL(PIO_OPEN, config, 0, 0);
}

bool kernel_pio_read(uint32_t handle, uint32_t *value)
{
    return arch_privileged() ? kernel_pio_read_impl(handle, value) : CALL(PIO_READ, handle, value, 0);
}

bool kernel_pio_close(uint32_t handle)
{
    return arch_privileged() ? kernel_pio_close_impl(handle) : CALL(PIO_CLOSE, handle, 0, 0);
}

uint32_t kernel_spi_init(unsigned bus, uint32_t baudrate)
{
    return arch_privileged() ? arch_spi_init(bus, baudrate) : CALL(SPI_INIT, bus, baudrate, 0);
}

bool kernel_spi_deinit(unsigned bus)
{
    return arch_privileged() ? arch_spi_deinit(bus) : CALL(SPI_DEINIT, bus, 0, 0);
}

uint32_t kernel_spi_set_baudrate(unsigned bus, uint32_t baudrate)
{
    return arch_privileged() ? arch_spi_set_baudrate(bus, baudrate) : CALL(SPI_SET_BAUDRATE, bus, baudrate, 0);
}

uint32_t kernel_spi_get_baudrate(unsigned bus)
{
    return arch_privileged() ? arch_spi_get_baudrate(bus) : CALL(SPI_GET_BAUDRATE, bus, 0, 0);
}

uint32_t kernel_spi_dma_open(unsigned bus)
{
    return arch_privileged() ? kernel_spi_dma_open_impl(bus) : CALL(SPI_DMA_OPEN, bus, 0, 0);
}

bool kernel_spi_dma_write(uint32_t handle, const uint16_t *data, size_t pixels)
{
    for (;;)
    {
        unsigned result = arch_privileged() ? kernel_spi_dma_write_impl(handle, data, pixels) :
                                              CALL(SPI_DMA_WRITE, handle, data, pixels);
        if (result)
        {
            return result == 1;
        }
    }
}

bool kernel_spi_dma_close(uint32_t handle)
{
    return arch_privileged() ? kernel_spi_dma_close_impl(handle) : CALL(SPI_DMA_CLOSE, handle, 0, 0);
}

void kernel_spi_dma_fired(unsigned bus)
{
    if (bus >= 2)
    {
        return;
    }

    uint32_t lock = arch_lock();
    bool woke = false;
    if (spi_dma[bus].owner && spi_dma[bus].active)
    {
        spi_dma[bus].signal.count = 1;
        woke = wake_waiters_irq(&spi_dma[bus].signal);
    }

    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }
}

uint32_t kernel_i2c_init(unsigned bus, uint32_t baudrate)
{
    return arch_privileged() ? arch_i2c_init(bus, baudrate) : CALL(I2C_INIT, bus, baudrate, 0);
}

uint32_t kernel_gpio_irq_open(unsigned pin, uint32_t events)
{
    return arch_privileged() ? kernel_gpio_irq_open_impl(pin, events) : CALL(GPIO_IRQ_OPEN, pin, events, 0);
}

bool kernel_gpio_irq_wait(uint32_t handle, uint32_t timeout_ms)
{
    for (;;)
    {
        uintptr_t result = arch_privileged() ? kernel_gpio_irq_wait_impl(handle, timeout_ms) : CALL(GPIO_IRQ_WAIT, handle, timeout_ms, 0);
        if (result)
        {
            return result == 1;
        }
    }
}

bool kernel_gpio_irq_close(uint32_t handle)
{
    return arch_privileged() ? kernel_gpio_irq_close_impl(handle) : CALL(GPIO_IRQ_CLOSE, handle, 0, 0);
}

/**
 * @brief Signal a GPIO edge event from the privileged interrupt handler.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns None.
 */
void kernel_gpio_irq_fired(unsigned pin, uint32_t events)
{
    if (pin >= KERNEL_MAX_GPIO_IRQ)
    {
        return;
    }

    uint32_t lock = arch_lock();
    bool woke = false;
    if (gpio_irq_owner[pin] && (gpio_irq_events[pin] & events))
    {
        gpio_irq_signal[pin].count = 1;
        woke = wake_waiters_irq(&gpio_irq_signal[pin]);
    }

    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }
}

/**
 * @brief Create a repeating hardware alarm owned by the calling process.
 * @param period_ms Repeating period in milliseconds.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t kernel_alarm_create(uint32_t period_ms)
{
    return arch_privileged() ? kernel_alarm_create_impl(period_ms) : CALL(ALARM_CREATE, period_ms, 0, 0);
}

/**
 * @brief Cancel an alarm owned by the calling process.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_alarm_cancel(uint32_t id)
{
    return arch_privileged() ? kernel_alarm_cancel_impl(id) : CALL(ALARM_CANCEL, id, 0, 0);
}

/**
 * @brief Signal the matching process alarm and return its next hardware deadline.
 * @param token Unique token passed to the hardware callback.
 * @returns Negative microsecond delay to repeat, or zero to stop.
 */
int64_t kernel_alarm_fired(uint32_t token)
{
    uint32_t lock = arch_lock();
    int64_t delay = 0;
    bool woke = false;
    struct kernel_alarm *alarm = find_alarm(token);
    if (alarm)
    {
        delay = -(int64_t)alarm->period_ms * 1000;
        alarm->signal.count = 1;
        woke = wake_waiters_irq(&alarm->signal);
    }

    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    return delay;
}

/**
 * @brief Wait for an alarm signal or cancellation.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_alarm_wait(uint32_t id)
{
    for (;;)
    {
        uintptr_t result = arch_privileged() ? kernel_alarm_wait_impl(id) : CALL(ALARM_WAIT, id, 0, 0);
        if (result)
        {
            return result == 1;
        }
    }
}

/**
 * @brief Perform exit for process management.
 * @returns None.
 */
void process_exit(void)
{
    if (!arch_privileged())
    {
        CALL(EXIT, 0, 0, 0);
    }

    else
    {
        process_exit_impl();
    }

    panic("process_exit: a process ran again after ending");
}

/**
 * @brief Perform kill for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_kill(uint32_t id)
{
    return arch_privileged() ? process_kill_impl(id) : CALL(KILL, id, 0, 0);
}

/**
 * @brief Perform cancel for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancel(uint32_t id)
{
    return arch_privileged() ? process_cancel_impl(id) : CALL(CANCEL, id, 0, 0);
}

/**
 * @brief Perform cancelled for process management.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancelled(void)
{
    return arch_privileged() ? process_cancelled_impl() : CALL(CANCELLED, 0, 0, 0);
}

/**
 * @brief Perform cancel requested for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_cancel_requested(uint32_t id)
{
    return arch_privileged() ? process_cancel_requested_impl(id) : CALL(CANCEL_REQUESTED, id, 0, 0);
}

/**
 * @brief Perform exists for process management.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_exists(uint32_t id)
{
    return arch_privileged() ? process_exists_impl(id) : CALL(EXISTS, id, 0, 0);
}

/**
 * @brief Set the foreground process owner for fault visibility (privileged callers only).
 * @param id Foreground process owner ID, or zero when no process owns the console.
 * @returns None.
 */
void kernel_set_foreground_process(uint32_t id)
{
    if (arch_privileged())
    {
        __atomic_store_n(&foreground_process_id, id, __ATOMIC_RELEASE);
    }
}

enum process_exit_reason kernel_process_exit_reason(uint32_t id)
{
    return arch_privileged() ? process_exit_reason_impl(id) : (enum process_exit_reason)CALL(PROCESS_EXIT_REASON, id, 0, 0);
}

void kernel_process_exit_code(int code)
{
    if (arch_privileged())
    {
        process_exit_code_impl(code);
    }

    else
    {
        CALL(PROCESS_EXIT_CODE, (uintptr_t)code, 0, 0);
    }
}

/**
 * @brief Perform current id for process management.
 * @returns Result of the operation.
 */
uint32_t process_current_id(void)
{
    return arch_privileged() ? process_current_id_impl() : CALL(CURRENT_ID, 0, 0, 0);
}

/**
 * @brief Thread current id.
 * @returns Result of the operation.
 */
uint32_t thread_current_id(void)
{
    if (!arch_privileged())
    {
        return CALL(THREAD_CURRENT_ID, 0, 0, 0);
    }

    uint32_t lock = arch_lock();
    struct thread *t = self();
    uint32_t id = t && t->process_id ? t->id : 0;
    arch_unlock(lock);
    return id;
}

/**
 * @brief Perform is idle for the kernel.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_is_idle(uint32_t id)
{
    return arch_privileged() ? kernel_is_idle_impl(id) : CALL(IS_IDLE, id, 0, 0);
}

/**
 * @brief Perform process service for the kernel.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_service(uint32_t id)
{
    if (!arch_privileged())
    {
        return CALL(SERVICE, id, 0, 0);
    }

    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (threads[i].id == id && threads[i].privileged && threads[i].arena_owned)
        {
            arch_unlock(lock);
            return true;
        }
    }

    arch_unlock(lock);
    return false;
}

/**
 * @brief Initialize idle threads and start both processor cores.
 * @returns None.
 */
void kernel_start(void)
{
    static const char *const idle_name[KERNEL_CORES] = {"idle0", "idle1"};
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        memset(idle_stack[core], STACK_FILL, IDLE_STACK_SIZE);
        init_thread(&idle[core], idle_name[core], idle_stack[core], IDLE_STACK_SIZE, idle_thread, NULL);
        idle[core].privileged = true;
        idle[core].ready_waiting = false;
    }

    kernel_message_text("kernel", SEVERITY_NORMAL, "Ready");

    started = true;
    arch_start();
}

/**
 * @brief Thread yield.
 * @returns None.
 */
void thread_yield(void)
{
    if (arch_privileged())
    {
        arch_pend_switch();
    }

    else
    {
        CALL(YIELD, 0, 0, 0);
    }
}

/**
 * @brief Thread sleep.
 * @param ms Ms supplied by the caller.
 * @returns None.
 */
void thread_sleep(uint32_t ms)
{
    if (arch_privileged())
    {
        thread_sleep_impl(ms);
    }

    else
    {
        CALL(SLEEP, ms, 0, 0);
    }
}

/**
 * @brief Perform mutex try lock for the kernel.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_mutex_try_lock(struct kernel_mutex *m)
{
    return arch_privileged() ? kernel_mutex_try_lock_impl(m) : CALL(MUTEX_TRY_LOCK, m, 0, 0);
}

/**
 * @brief Perform mutex lock for the kernel.
 * @param m Mutex to operate on.
 * @returns None.
 */
void kernel_mutex_lock(struct kernel_mutex *m)
{
    if (arch_privileged())
    {
        kernel_mutex_lock_impl(m);
    }

    else
    {
        uintptr_t result;
        do
        {
            result = CALL(MUTEX_LOCK, m, 0, 0);
        } while (result == 0);
    }
}

/**
 * @brief Perform mutex lock cancelable for the kernel.
 * @param m Mutex to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_mutex_lock_cancelable(struct kernel_mutex *m)
{
    if (arch_privileged())
    {
        return kernel_mutex_lock_cancelable_impl(m);
    }

    for (;;)
    {
        uintptr_t result = CALL(MUTEX_LOCK_CANCELABLE, m, 0, 0);
        if (result)
        {
            return result == 1;
        }
    }
}

/**
 * @brief Perform mutex unlock for the kernel.
 * @param m Mutex to operate on.
 * @returns None.
 */
void kernel_mutex_unlock(struct kernel_mutex *m)
{
    if (arch_privileged())
    {
        kernel_mutex_unlock_impl(m);
    }

    else
    {
        CALL(MUTEX_UNLOCK, m, 0, 0);
    }
}

bool kernel_bus_lock(enum kernel_bus bus, unsigned index)
{
    for (;;)
    {
        uintptr_t result = arch_privileged() ? kernel_bus_lock_impl(bus, index) : CALL(BUS_LOCK, bus, index, 0);
        if (result)
        {
            return result == 1;
        }
    }
}

bool kernel_bus_try_lock(enum kernel_bus bus, unsigned index)
{
    return arch_privileged() ? kernel_bus_try_lock_impl(bus, index) : CALL(BUS_TRY_LOCK, bus, index, 0);
}

bool kernel_bus_unlock(enum kernel_bus bus, unsigned index)
{
    return arch_privileged() ? kernel_bus_unlock_impl(bus, index) : CALL(BUS_UNLOCK, bus, index, 0);
}

/**
 * @brief Perform semaphore wait for the kernel.
 * @param s Semaphore to operate on.
 * @returns None.
 */
void kernel_semaphore_wait(struct kernel_semaphore *s)
{
    if (arch_privileged())
    {
        kernel_semaphore_wait_impl(s);
    }

    else
    {
        while (!CALL(SEMAPHORE_WAIT, s, 0, 0))
        {
        }
    }
}

/**
 * @brief Perform semaphore wait cancelable for the kernel.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_semaphore_wait_cancelable(struct kernel_semaphore *s)
{
    if (arch_privileged())
    {
        return kernel_semaphore_wait_cancelable_impl(s);
    }

    for (;;)
    {
        uintptr_t result = CALL(SEMAPHORE_WAIT_CANCELABLE, s, 0, 0);
        if (result)
        {
            return result == 1;
        }
    }
}

/**
 * @brief Perform semaphore try wait for the kernel.
 * @param s Semaphore to operate on.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_semaphore_try_wait(struct kernel_semaphore *s)
{
    return arch_privileged() ? kernel_semaphore_try_wait_impl(s) : CALL(SEMAPHORE_TRY_WAIT, s, 0, 0);
}

/**
 * @brief Perform semaphore signal for the kernel.
 * @param s Semaphore to operate on.
 * @returns None.
 */
void kernel_semaphore_signal(struct kernel_semaphore *s)
{
    if (arch_privileged())
    {
        kernel_semaphore_signal_impl(s);
    }

    else
    {
        CALL(SEMAPHORE_SIGNAL, s, 0, 0);
    }
}

/**
 * @brief Perform free for the kernel.
 * @param memory Memory supplied by the caller.
 * @returns None.
 */
void kernel_free(void *memory)
{
    if (arch_privileged())
    {
        kernel_free_impl(memory);
    }

    else
    {
        CALL(FREE, memory, 0, 0);
    }
}

/**
 * @brief Perform malloc for the kernel.
 * @param size Size in bytes.
 * @returns Allocated or stored pointer, or NULL when unavailable.
 */
void *kernel_malloc(size_t size)
{
    return (void *)(arch_privileged() ? (uintptr_t)kernel_malloc_impl(size) : CALL(MALLOC, size, 0, 0));
}

/**
 * @brief Perform heap info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_heap_info(struct heap_info *info)
{
    if (arch_privileged())
    {
        kernel_heap_info_impl(info);
    }

    else
    {
        CALL(HEAP_INFO, info, 0, 0);
    }
}

/**
 * @brief Thread spawn.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t thread_spawn(const char *name, process_entry_t entry, void *arg, size_t stack_size)
{
    if (arch_privileged())
    {
        return thread_spawn_impl(name, entry, arg, stack_size);
    }

    struct thread_spawn_args args = {name, entry, arg, stack_size};
    return CALL(THREAD_SPAWN, &args, 0, 0);
}

/**
 * @brief Perform service create for the kernel.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t kernel_service_create(const char *name, process_entry_t entry, void *arg, size_t stack_size)
{
    if (!arch_privileged())
    {
        return 0;
    }

    uint32_t id;
    create_process(name, entry, arg, stack_size, 0, &id, true);
    return id;
}

/**
 * @brief Perform create sized for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create_sized(const char *name, process_entry_t entry, void *arg, size_t stack_size)
{
    return process_create_with_heap(name, entry, arg, stack_size, 0);
}

/**
 * @brief Perform create with heap for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @param stack_size Stack size in bytes.
 * @param heap_size Heap size in bytes.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create_with_heap(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size)
{
    if (arch_privileged())
    {
        return process_create_impl(name, entry, arg, stack_size, heap_size);
    }

    struct process_create_args args = {name, entry, arg, stack_size, heap_size};
    return CALL(CREATE, &args, 0, 0);
}

/**
 * @brief Perform create for process management.
 * @param name Command or execution-context name.
 * @param entry Entry function.
 * @param arg Opaque entry argument.
 * @returns Nonzero ID on success, or zero when unavailable.
 */
uint32_t process_create(const char *name, process_entry_t entry, void *arg)
{
    return process_create_sized(name, entry, arg, KERNEL_STACK_SIZE);
}

/**
 * @brief Perform process info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @param max Maximum entries to return.
 * @returns Number of entries or items.
 */
unsigned kernel_process_info(process_info_t *info, unsigned max)
{
    if (arch_privileged())
    {
        return kernel_process_info_impl(info, max);
    }

    return CALL(PROCESS_INFO, info, max, 0);
}

/**
 * @brief Perform cpu info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_cpu_info(struct cpu_info *info)
{
    if (arch_privileged())
    {
        kernel_cpu_info_impl(info);
    }

    else
    {
        CALL(CPU_INFO, info, 0, 0);
    }
}

/**
 * @brief Perform message text for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param message NUL-terminated message.
 * @returns None.
 */
void kernel_message_text(const char *category, enum severity severity, const char *message)
{
    if (arch_privileged())
    {
        kernel_message_text_impl(category, severity, message);
    }

    else
    {
        CALL(MESSAGE_TEXT, category, severity, message);
    }
}

/**
 * @brief Perform messagev for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param args Variable argument list.
 * @returns None.
 */
void kernel_messagev(const char *category, enum severity severity, const char *format, va_list args)
{
    char text[KERNEL_MESSAGE_TEXT_SIZE];
    int length = vsnprintf(text, sizeof text, format, args);
    if (length < 0)
    {
        kernel_message_text(category, SEVERITY_ERROR, "message: formatting failed");
        return;
    }

    kernel_message_text(category, severity, text);
}

/**
 * @brief Perform message for the kernel.
 * @param category Message category.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void kernel_message(const char *category, enum severity severity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    kernel_messagev(category, severity, format, args);
    va_end(args);
}

/**
 * @brief Perform message read for the kernel.
 * @param position Cursor, byte, or message position.
 * @param info Destination for a snapshot or information structure.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_message_read(uint64_t *position, struct message_info *info)
{
    return arch_privileged() ? kernel_message_read_impl(position, info) : CALL(MESSAGE_READ, position, info, 0);
}

/**
 * @brief Perform ticks for the kernel.
 * @returns Core-zero scheduler tick count.
 */
uint32_t kernel_ticks(void)
{
    return arch_privileged() ? ticks : CALL(TICKS, 0, 0, 0);
}

/**
 * @brief Perform load info for the kernel.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void kernel_load_info(struct kernel_load *info)
{
    if (arch_privileged())
    {
        kernel_load_info_impl(info);
    }

    else
    {
        CALL(LOAD_INFO, info, 0, 0);
    }
}

/**
 * @brief Advance core-zero time, wake sleeping threads, and request a context switch.
 * @returns None.
 */
void kernel_tick(void)
{
    bool woke = false;
    uint32_t lock = arch_lock();
    unsigned core = arch_core();
    sample_kernel_stack(core);
    // Both cores tick at the same rate, so only one of them keeps the time.
    if (core == 0)
    {
        ticks++;
        uptime_ticks++;
        uint32_t now = 0;
        for (unsigned slot = 0; slot < KERNEL_MAX_PROCESSES; slot++)
        {
            struct thread *t = &threads[slot];
            // Signed difference, so this still works when the tick counter wraps
            if ((t->state == PROCESS_SLEEPING || (t->state == PROCESS_BLOCKED && t->wait_timed)) &&
                (int32_t)(ticks - t->wake_tick) >= 0)
            {
                if (!woke)
                {
                    now = arch_micros();
                }

                if (t->state == PROCESS_BLOCKED)
                {
                    t->wait_expired = true;
                }

                ready(t, now);
                woke = true;
            }
        }
    }

    arch_unlock(lock);

    if (woke)
    {
        arch_wake_cores();
    }

    // The running thread's time slice is over: let the scheduler choose again
    arch_pend_switch();
}

/**
 * @brief Release the outgoing thread and choose the next ready thread on this core.
 * @returns Incoming thread, or this core's idle thread.
 */
struct thread *kernel_pick_next(void)
{
    uint32_t lock = arch_lock(); // Lock.
    unsigned core = arch_core(); // Current or last core, or -1 when not yet run.
    sample_kernel_stack(core);
    uint32_t now = arch_micros();                 // Now.
    struct thread *next = &idle[core];            // Next.
    char overflow_name[KERNEL_PROCESS_NAME_SIZE]; // Overflow name.
    uint32_t overflow_id = 0;                     // Overflow id.
    bool overflow_visible = false;                // Whether the faulting process owns the console.
    bool woke = false;                            // Woke.

    if (kernel_current[core] != NULL)
    {
        struct thread *outgoing = kernel_current[core];
        // Charge the outgoing thread for the turn it has just had
        uint32_t elapsed = (uint32_t)(now - outgoing->run_start);
        outgoing->cpu_us += elapsed;
        outgoing->cpu_us_core[core] += elapsed;
        outgoing->on_core = false;
        if (outgoing != &idle[core] && outgoing->state == PROCESS_READY)
        {
            ready(outgoing, now);
        }

        if (outgoing->state == PROCESS_EXITING)
        {
            outgoing->state = PROCESS_UNUSED;
            release_process_mutexes(outgoing);
        }

        if (outgoing->state != PROCESS_UNUSED && outgoing != &idle[core] && stack_overflowed(outgoing))
        {
            copy_process_name(overflow_name, outgoing->name);
            overflow_id = outgoing->id;
            overflow_visible = outgoing->process_id &&
                               __atomic_load_n(&foreground_process_id, __ATOMIC_ACQUIRE) == outgoing->process_id;
            if (outgoing->process_id)
            {
                record_process_exit(outgoing->process_id, PROCESS_EXIT_CRASHED);
            }

            outgoing->state = PROCESS_UNUSED;
            outgoing->ready_waiting = false;
            woke = release_process_mutexes(outgoing);
        }
    }

    next = normal_due[core] ? normal_ready() : NULL;
    if (next)
    {
        normal_due[core] = false;
    }

    else
    {
        next = irq_queue_pop();
        if (next)
        {
            normal_due[core] = true;
        }

        else
        {
            next = normal_ready();
            if (next)
            {
                normal_due[core] = false;
            }

            else
            {
                next = &idle[core];
            }
        }
    }

    stop_ready_wait(next, now);
    next->on_core = true;
    next->last_core = (int)core;
    next->run_start = now;
    kernel_current[core] = next;
    arch_set_privilege(next->privileged);
    if (next->arena)
    {
        arch_set_process_memory((uintptr_t)next->stack_limit, next->stack_size,
                                (uintptr_t)next->heap_start, next->heap_size);
    }

    else
    {
        arch_set_process_memory(0, 0, 0, 0);
    }

    arch_unlock(lock);
    if (overflow_id)
    {
        report_process_fault(overflow_name, overflow_id, 0, 0, 0, 0, "Stack Overflow", overflow_visible);
        if (woke)
        {
            arch_wake_cores();
        }
    }

    return next;
}

/**
 * @brief Classify, log, and terminate a process fault without stopping the kernel.
 * @param cfsr Configurable Fault Status Register value.
 * @param address Fault address when available.
 * @param pc Faulting program counter.
 * @param kind Fault category.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_fault_details(uint32_t cfsr, uint32_t address, uint32_t pc, unsigned kind)
{
    uint32_t lock = arch_lock(); // Lock.
    struct thread *t = self();   // T.
    if (!t || t->privileged || !t->arena)
    {
        arch_unlock(lock);
        return false;
    }

    char name_storage[KERNEL_PROCESS_NAME_SIZE]; // NUL-terminated copy of the scheduler name.
    copy_process_name(name_storage, t->name);
    uint32_t id = t->id;                                       // Unique identifier for this object or scheduler entry.
    const char *reason = fault_reason(t, cfsr, address, kind); // Reason.
    bool visible = t->process_id && __atomic_load_n(&foreground_process_id, __ATOMIC_ACQUIRE) == t->process_id;
    if (t->process_id)
    {
        record_process_exit(t->process_id, PROCESS_EXIT_CRASHED);
    }

    arch_unlock(lock);
    report_process_fault(name_storage, id, cfsr, address, pc, kind, reason, visible);

    lock = arch_lock();
    t->state = PROCESS_UNUSED;
    t->ready_waiting = false;
    bool woke = release_process_mutexes(t); // Woke.
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }

    arch_pend_switch();
    return true;
}

/**
 * @brief Terminate a process after an explicit kernel-detected fault.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_process_fault(void)
{
    return kernel_process_fault_details(0, 0, 0, 0);
}

/**
 * @brief Perform started for the kernel.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool kernel_started(void)
{
    return arch_privileged() ? started : CALL(STARTED, 0, 0, 0);
}

/**
 * @brief Perform storage for process management.
 * @returns Allocated or stored pointer, or NULL when unavailable.
 */
void *process_storage(void)
{
    if (!arch_privileged())
    {
        return (void *)CALL(STORAGE_GET, 0, 0, 0);
    }

    uint32_t lock = arch_lock();                   // Lock.
    struct thread *t = self();                     // T.
    struct thread *owner = process_owner(t);       // Owning thread or process identifier.
    void *storage = owner ? owner->storage : NULL; // Process-owned state retained across repeated invocations.
    arch_unlock(lock);
    return storage; // Process-owned state retained across repeated invocations.
}

/**
 * @brief Perform set storage for process management.
 * @param storage Storage supplied by the caller.
 * @returns None.
 */
void process_set_storage(void *storage)
{
    if (!arch_privileged())
    {
        CALL(STORAGE_SET, storage, 0, 0);
        return;
    }

    uint32_t lock = arch_lock();             // Lock.
    struct thread *t = self();               // T.
    struct thread *owner = process_owner(t); // Owning thread or process identifier.
    if (owner)
    {
        owner->storage = storage;
    }

    arch_unlock(lock);
}

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    return arch_privileged() ? shared_register_impl(key, type, max_len) : CALL(SHARED_REGISTER, key, type, max_len);
}

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    return arch_privileged() ? shared_publish_impl(key, value, len) : CALL(SHARED_PUBLISH, key, value, len);
}

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status shared_read_result(const char *key, struct shared_memory_value *out, size_t capacity)
{
    return arch_privileged() ? shared_read_impl(key, out, capacity) : CALL(SHARED_READ, key, out, capacity);
}

const struct shared_view *shared_lookup(const char *key)
{
    return (const struct shared_view *)(arch_privileged() ? (uintptr_t)shared_lookup_impl(key) : CALL(SHARED_LOOKUP, key, 0, 0));
}

struct shared_region *shared_region_claim(const char *name, uint32_t width, uint32_t height)
{
    return (struct shared_region *)(arch_privileged() ? (uintptr_t)shared_region_claim_impl(name, width, height) :
                                                      CALL(SHARED_REGION_CLAIM, name, width, height));
}

struct shared_region *shared_region_lookup(const char *name)
{
    return (struct shared_region *)(arch_privileged() ? (uintptr_t)shared_region_lookup_impl(name) :
                                                      CALL(SHARED_REGION_LOOKUP, name, 0, 0));
}

bool shared_region_release(struct shared_region *region)
{
    return arch_privileged() ? shared_region_release_impl(region) : CALL(SHARED_REGION_RELEASE, region, 0, 0);
}

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status shared_snapshot_result(uint32_t index, struct shared_memory_value *out, size_t capacity)
{
    return arch_privileged() ? shared_snapshot_impl(index, out, capacity) : CALL(SHARED_SNAPSHOT, index, out, capacity);
}

/**
 * @brief Result codes for shared-value operations.
 */
enum shared_status shared_info_result(struct shared_pool_info *info)
{
    return arch_privileged() ? shared_info_impl(info) : CALL(SHARED_INFO, info, 0, 0);
}

/**
 * @brief Handle count for the packed shared-value pool.
 * @returns Number of entries or items.
 */
uint32_t shared_count(void)
{
    if (!arch_privileged())
    {
        return CALL(SHARED_COUNT, 0, 0, 0);
    }

    uint32_t lock = arch_lock();        // Lock.
    uint32_t count = shared_pool_count; // Successful publications, or number of entries according to context.
    arch_unlock(lock);
    return count; // Successful publications, or number of entries according to context.
}

/**
 * @brief Perform shared memory for the kernel.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
void *kernel_shared_memory(size_t *size)
{
    if (!size)
    {
        return shared_memory + KERNEL_SHARED_RESERVED_SIZE;
    }

    if (!arch_privileged())
    {
        return (void *)CALL(SHARED_MEMORY, size, 0, 0);
    }

    *size = KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE;
    return shared_memory + KERNEL_SHARED_RESERVED_SIZE;
}

bool kernel_gpio_pulls(unsigned pin, bool up, bool down)
{
    return arch_privileged() ? arch_gpio_pulls(pin, up, down) : CALL(GPIO_PULLS, pin, up, down);
}

bool kernel_gpio_init(unsigned pin)
{
    return arch_privileged() ? arch_gpio_config(pin, 0, true) : CALL(GPIO_CONFIG, pin, 0, true);
}

bool kernel_gpio_set_function(unsigned pin, unsigned function)
{
    return arch_privileged() ? arch_gpio_config(pin, function, false) : CALL(GPIO_CONFIG, pin, function, false);
}

/**
 * @brief Perform shared region for the kernel.
 * @param size Size in bytes.
 * @returns Result of the operation.
 */
void *kernel_shared_region(size_t *size)
{
    if (size)
    {
        *size = sizeof shared_memory;
    }

    return shared_memory; // Fixed RAM exposed to all processes and the console registry.
}

/**
 * @brief Perform console write for the kernel.
 * @param text NUL-terminated text.
 * @returns None.
 */
void kernel_console_write(const char *text)
{
    if (!text)
    {
        return;
    }

    if (arch_privileged())
    {
        printf("%s", text);
        return;
    }

    size_t length = length_up_to(text, 512); // Number of bytes in the editable command line.
    while (length)
    {
        size_t queued = CALL(CONSOLE_WRITE, text, length, 0);
        if (queued == CONSOLE_INVALID)
        {
            return;
        }

        if (!queued)
        {
            thread_yield();
            continue;
        }

        text += queued;
        length -= queued;
    }
}

/**
 * @brief Perform console drain for the kernel.
 * @returns None.
 */
void kernel_console_drain(void)
{
    if (arch_privileged())
    {
        kernel_console_drain_impl();
    }
}

/**
 * @brief Perform usbboot for the kernel.
 * @returns None.
 */
void kernel_usbboot(void)
{
    if (arch_privileged())
    {
        arch_usbboot();
    }

    else
    {
        CALL(USBBOOT, 0, 0, 0);
    }

    panic("usbboot returned");
}

/**
 * @brief Dispatch a system call from the interrupted register frame.
 * @param frame Frame supplied by the caller.
 * @returns None.
 */
void kernel_svcall(uintptr_t *frame)
{
    frame[0] = kernel_syscall(frame[0], frame[1], frame[2], frame[3]);
}
