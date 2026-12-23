// Public API of the kernel: what application code is allowed to call.

#ifndef KERNEL_H
#define KERNEL_H

#include <stdbool.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "shared.h"

#define KERNEL_CORES 2 // RP2350 has two processor cores
#define KERNEL_MAX_PROCESSES 32 // processes (one initial thread each) that can exist at once
#define KERNEL_MAX_THREADS KERNEL_MAX_PROCESSES // legacy name for parked processes
#define KERNEL_STACK_SIZE 2048 // bytes of stack a process's initial thread gets unless it asks for a different size; a multiple of 8
#define KERNEL_TICK_MS 1 // time between timer interrupts
#ifndef KERNEL_ARENA_SIZE
#define KERNEL_ARENA_SIZE 8192 // RAM allocated per process; must be a multiple of 32
#endif
#define KERNEL_ARENA_GUARD 32
#define KERNEL_SHARED_SIZE 12288
#define KERNEL_SHARED_RESERVED_SIZE 8192 // console/process state; public shared RAM starts after this
#define KERNEL_MAX_HEAP_BLOCKS 256
#define KERNEL_PROCESS_NAME_SIZE 32
#define KERNEL_SERIAL_SIZE 33
// The most entries kernel_process_info() can return, including kernel idle threads.
#define KERNEL_MAX_PROCESS_INFO (KERNEL_MAX_PROCESSES + KERNEL_CORES)
// Bytes kept of a message's category and of its text, the end-of-string
// included. Anything longer is cut short.
#define KERNEL_MESSAGE_CATEGORY_SIZE 16
#define KERNEL_MESSAGE_TEXT_SIZE 128

typedef void (*process_entry_t)(void *arg);
typedef process_entry_t thread_entry_t; // legacy name for parked processes

typedef enum process_state
{
    PROCESS_UNUSED,
    PROCESS_READY,
    PROCESS_SLEEPING,
    PROCESS_BLOCKED,
    PROCESS_EXITING,
} process_state_t;

// Legacy names for the parked processes; the scheduler still uses these states.
#define thread_state process_state
#define THREAD_UNUSED PROCESS_UNUSED
#define THREAD_READY PROCESS_READY
#define THREAD_SLEEPING PROCESS_SLEEPING
#define THREAD_BLOCKED PROCESS_BLOCKED
#define THREAD_EXITING PROCESS_EXITING

// Ticks and idle time from the same instant, for a task manager.
struct kernel_load
{
    uint32_t ticks;
    uint32_t idle[KERNEL_CORES]; // legacy tick samples
    uint64_t idle_us[KERNEL_CORES]; // measured idle time per core
};

// A snapshot of a process's initial thread, for a task manager.
struct process_info
{
    uint32_t id; // unique to this thread: a later thread never gets the same one
    uint32_t process_id; // owning process; equal to id for its initial thread
    uint32_t parent_id; // thread that spawned it; zero for initial threads and idle threads
    const char *name;
    char name_storage[KERNEL_PROCESS_NAME_SIZE];
    process_state_t state;
    bool running; // a core is running it right now
    bool idle; // one of the cores' idle threads, outside the application thread slots
    bool cancel_requested;
    int core; // the core it is on, or was last on; -1 if it has not run yet
    uint64_t cpu_us; // processor time it has used so far, in microseconds
    uint64_t cpu_us_core[KERNEL_CORES]; // processor time attributed to each core
    uint64_t cpu_wait_us; // total time ready but not running; zero for idle threads
    uint64_t age_us; // time since creation, including sleeping and blocked time
    uint32_t stack_size; // bytes of stack it was given
    uint32_t stack_peak; // the most of that it has ever used; equal to stack_size means it overflowed
    uint32_t heap_bytes; // memory it holds from kernel_malloc()
};

typedef struct process_info process_info_t;
#define thread_info process_info

struct kernel_mutex;

struct thread
{
    void *sp; // saved stack pointer; NULL marks an invalid outgoing stack
    void *stack_limit; // lowest address of its stack; NULL if the slot has no stack
    size_t stack_size; // how many bytes of stack there are above that
    process_state_t state;
    uint32_t wake_tick; // when a sleeping thread becomes ready again
    const void *waiting_for; // the mutex or semaphore a blocked thread is waiting for

    // True from the moment a core chooses this thread until that core has
    // switched away from it and finished saving its registers. While it is
    // true no other core may run the thread, whatever its state says, and
    // its slot may not be given to a new thread.
    bool on_core;
    bool heap_operation;
    bool cancel_pending;
    bool cancel_requested;
    bool ready_waiting; // ready_since is running; false while on a core or blocked/sleeping
    bool privileged; // only kernel idle threads run privileged in Thread mode
    bool arena_owned;
    uint8_t *arena;
    void *arena_allocation;
    uint8_t *heap_start;
    size_t heap_size;
    size_t heap_cursor;
    struct kernel_mutex *mutexes;

    const char *name;
    char name_storage[KERNEL_PROCESS_NAME_SIZE];
    uint32_t id; // unique to this thread
    int last_core; // the core that chose it most recently, or -1
    uint32_t run_start; // when that core chose it, in microseconds
    uint64_t cpu_us; // processor time used in all its earlier turns
    uint64_t cpu_us_core[KERNEL_CORES];
    uint64_t cpu_wait_us; // time spent ready but not on a core
    uint64_t created_tick; // uptime_ticks when this thread was created
    uint32_t ready_since; // arch_micros() when it last became ready and not on a core
    uint32_t heap_bytes; // memory it holds from kernel_malloc()
    void *storage; // process-owned state retained across repeated invocations
    uint32_t process_id; // owner process ID; equal to id for the initial thread
    uint32_t parent_id; // thread that spawned it; zero for initial threads and idle threads
    bool process_owner;
    void *thread_stack_allocation;
};

// A mutex guards data that more than one thread uses: a thread locks it,
// uses the data, and unlocks it, and no other thread can be in between at
// the same time. A zero-initialised mutex (a static one, say) starts
// unlocked. Mutexes are for threads only, not interrupt handlers.
struct kernel_mutex
{
    struct thread *owner; // the thread holding it, or NULL when unlocked
    struct kernel_mutex *next_owned; // kernel-only ownership chain
};

// A semaphore counts signals that have arrived and not yet been taken. It is
// how an interrupt handler hands work to a thread: the handler signals, and
// a thread that was waiting wakes up and deals with it. A zero-initialised
// semaphore (a static one, say) starts with nothing to take.
struct kernel_semaphore
{
    uint32_t count; // signals not yet taken
};

// The processor the kernel is running on, for display.
struct cpu_info
{
    const char *chip; // RP2350
    const char *core; // Cortex-M33
    const char *board; // the board the firmware was built for, for example "pico2"
    const char *serial; // this board's own unique number, as hex digits
    char serial_storage[KERNEL_SERIAL_SIZE];
    const char *architecture; // ARMv8-M Mainline
    uint32_t clock_hz; // system clock frequency
    unsigned cores; // processor cores running threads
    bool fpu; // hardware floating point
    unsigned mpu_regions; // MPU regions per core
    uint32_t ram_bytes; // SRAM, including the 8 KiB of scratch RAM
    uint32_t static_ram_bytes; // fixed RAM from the start of SRAM through __end__, including dmesg
    uint32_t scratch_ram_bytes; // the separate scratch RAM not used by the heap
    uint32_t flash_bytes; // flash capacity configured for the board
    uint32_t firmware_bytes; // size of the image in flash
    uint32_t reset_reason; // raw watchdog REASON register at boot
    uint32_t watchdog_scratch[8]; // raw watchdog scratch registers at boot; 4-7 are reserved by the SDK
};

// The state of process arenas, in bytes. `used` and `peak` count requested
// heap bytes plus stacks; bookkeeping is outside the arenas.
struct heap_info
{
    uint32_t size; // maximum arena capacity, not reserved at boot
    uint32_t used; // in use: what threads hold from kernel_malloc(), plus thread stacks
    uint32_t stacks; // how much of `used` is thread stacks
    uint32_t thread_stack_bytes; // nested thread stacks allocated outside process arenas
    uint32_t quarantined; // reserved for compatibility; process arenas are reusable
    uint32_t peak; // the highest `used` has ever been
    uint32_t dmesg_bytes; // fixed RAM reserved for the message ring, not part of `used`
    uint32_t arena_size; // allocated RAM per process, including guard, stack and heap
    uint32_t arena_bytes; // arenas currently allocated from the kernel heap
    uint32_t shared_size; // fixed shared RAM mapped into every process
    uint32_t kernel_stack_size; // combined kernel/exception stacks for both cores
    uint32_t kernel_stack_peak; // combined observed high-water marks
};

// How serious a message is.
enum severity
{
    SEVERITY_NORMAL,
    SEVERITY_WARNING,
    SEVERITY_ERROR,
    SEVERITY_CRITICAL,
};

// One message from the kernel's message buffer, for dmesg.
struct message_info
{
    uint32_t tick; // when it was written: what kernel_ticks() was then
    enum severity severity;
    char category[KERNEL_MESSAGE_CATEGORY_SIZE];
    char text[KERNEL_MESSAGE_TEXT_SIZE];
};

static inline const char *process_state_name(const struct process_info *thread)
{
    if (thread->state == THREAD_EXITING)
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
    case THREAD_READY:
        return "ready";

    case THREAD_SLEEPING:
        return "sleeping";

    case THREAD_BLOCKED:
        return "blocked";

    case THREAD_EXITING:
        return "exiting";

    default:
        return "?";
    }
}

// Create a process and its initial thread. It starts unprivileged at entry(arg),
// and ends when entry returns or it calls process_exit(). May be called before
// kernel_start() or from a running process. Returns a unique nonzero process ID,
// or 0 if no stack memory or process slot is available. No kernel pointer is
// returned to process code.
//
// The stack is fixed. The private heap grows inside the allocated arena.
// The name is copied; arg must be NULL, in flash, or in fixed shared memory.
uint32_t process_create(const char *name, process_entry_t entry, void *arg);
uint32_t process_create_sized(const char *name, process_entry_t entry, void *arg, size_t stack_size);
// heap_size caps the private heap; 0 means use the remaining arena.
uint32_t process_create_with_heap(const char *name, process_entry_t entry, void *arg, size_t stack_size, size_t heap_size);
// Trusted boot service: privileged, but still has a process ID and arena.
// Returns 0 when called by unprivileged code.
uint32_t kernel_service_create(const char *name, process_entry_t entry, void *arg, size_t stack_size);

// End the calling process and its initial thread.
void process_exit(void) __attribute__((noreturn));

// Stop a process by ID. A running process leaves at its next context switch.
bool process_kill(uint32_t id);
// Request that a process exit at a safe point; it remains runnable to clean up.
bool process_cancel(uint32_t id);
bool process_cancelled(void);
bool thread_cancelled(void);
bool process_cancel_requested(uint32_t id);
// Scheduler thread ID (different from the process ID for nested threads).
uint32_t thread_current_id(void);
// Create a thread in the caller's process. It shares the process heap and
// receives its own stack; the caller is its parent thread. Returns 0 if no
// scheduler slot or stack memory is free.
uint32_t thread_spawn(const char *name, thread_entry_t entry, void *arg, size_t stack_size);
// Per-process storage for repeated invocations such as watch top.
void *process_storage(void);
void process_set_storage(void *storage);
// Includes targets still leaving their core after a kill. Faults terminate
// immediately. Kernel idle threads are reported as existing, but are not processes.
bool process_exists(uint32_t id);
uint32_t process_current_id(void);
bool kernel_is_idle(uint32_t id);
bool kernel_process_service(uint32_t id);

// Parked process compatibility only; these must not be called by unprivileged code.
struct thread *thread_create(const char *name, thread_entry_t entry, void *arg);
struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t stack_size);
#define thread_exit process_exit
#define thread_kill process_kill
#define thread_cancel process_cancel
#define thread_cancel_requested process_cancel_requested
#define thread_exists process_exists
#define thread_is_idle kernel_is_idle
#define thread_state_name process_state_name
#define KERNEL_MAX_THREAD_INFO KERNEL_MAX_PROCESS_INFO
#define kernel_thread_info kernel_process_info

// Hand the CPU to the first thread. Never returns.
void kernel_start(void) __attribute__((noreturn));

// Give up the CPU. Returns when it is this thread's turn again. Optional:
// the timer interrupt takes the CPU away after KERNEL_TICK_MS regardless.
void thread_yield(void);

// Stop running for this long and leave the CPU to the other threads. The
// time is counted in whole ticks, so it can be up to one tick short.
void thread_sleep(uint32_t ms);

// Take the mutex. If another thread holds it, wait (without using the CPU)
// until it is free. A thread must not lock a mutex it already holds.
void kernel_mutex_lock(struct kernel_mutex *m);
bool kernel_mutex_try_lock(struct kernel_mutex *m);
// Like kernel_mutex_lock(), but returns false if cancellation was requested.
// Use this for waits in tasks that need to clean up; only unlock if it returns true.
bool kernel_mutex_lock_cancelable(struct kernel_mutex *m);

// Give the mutex up. Only the thread that locked it may unlock it, and it
// must do so before it ends, or any thread waiting for it waits forever.
void kernel_mutex_unlock(struct kernel_mutex *m);

// Take one signal. If there is none, wait (without using a core) until one
// arrives. For threads only.
void kernel_semaphore_wait(struct kernel_semaphore *s);
// Like kernel_semaphore_wait(), but returns false on cancellation without
// consuming a signal.
bool kernel_semaphore_wait_cancelable(struct kernel_semaphore *s);
bool kernel_semaphore_try_wait(struct kernel_semaphore *s);

// Add one signal and wake any thread waiting for it. May be called from a
// thread or from an interrupt handler. It never waits. Signals are not lost
// if no thread is waiting: they are counted, and taken by later waits.
//
// The woken thread runs as soon as a core is free: at once if one is idle,
// otherwise when it next gets a turn, which can be a few ticks if every core
// is busy.
void kernel_semaphore_signal(struct kernel_semaphore *s);

// Describe every thread that exists, each core's idle thread included, all
// at the same instant. Fills at most `max` entries and returns how many.
unsigned kernel_process_info(process_info_t *info, unsigned max);

// Private process heap. Allocations are aligned to 8 bytes, only the owning
// process may free them, and process exit reclaims them. Not for interrupts.
// Returns NULL if there is no process, size is zero, or the heap is exhausted.
void *kernel_malloc(size_t size);
void kernel_free(void *memory);
void kernel_heap_info(struct heap_info *info);
// Fixed RAM shared by all processes; size is optional. Not private.
void *kernel_shared_memory(size_t *size);
void *kernel_shared_region(size_t *size);
void kernel_console_write(const char *text);
void kernel_console_drain(void);
void kernel_usbboot(void) __attribute__((noreturn));

void kernel_cpu_info(struct cpu_info *info);

// Add a message to the kernel's message buffer, which `dmesg` displays.
// `category` is a word for what the message is about: "heap", say. The
// strings are copied, so they need not last beyond the call. Text longer than
// 99 characters is cut short; a formatting failure is recorded as an error.
//
// The buffer keeps the most recent messages. When it is full, the oldest are
// overwritten to make room. Formatting is done before taking the kernel lock.
// Use kernel_message_text() for plain text from interrupt handlers or small
// stacks: it never calls printf. The formatted versions need room for it.
void kernel_message(const char *category, enum severity severity, const char *format, ...) __attribute__((format(printf, 3, 4)));
void kernel_messagev(const char *category, enum severity severity, const char *format, va_list args) __attribute__((format(printf, 3, 0)));
void kernel_message_text(const char *category, enum severity severity, const char *message);

// Read the message buffer, oldest message first. Set a position to 0, then
// call this until it returns false: each call fills in one message and moves
// the position on to the next. Messages written in the meantime are read
// too. If the message at the position has been overwritten by then, reading
// carries on from the oldest one there is.
bool kernel_message_read(uint64_t *position, struct message_info *info);

// Ticks since kernel_start(), and legacy samples of ticks that found a core
// idle. Use kernel_load_info().idle_us for measured CPU load.
uint32_t kernel_ticks(void);
uint32_t kernel_idle_ticks(unsigned core);
// Read the global tick and both cores' idle time together. The kernel lock
// makes this a single snapshot, without waiting for a thread.
void kernel_load_info(struct kernel_load *info);

bool kernel_started(void);

#endif
