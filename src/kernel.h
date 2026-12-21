// Public API of the kernel: what application code is allowed to call.

#ifndef KERNEL_H
#define KERNEL_H

#include <stdbool.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define KERNEL_CORES 2         // both chips have two processor cores
#define KERNEL_MAX_THREADS 32  // threads that can exist at the same time
#define KERNEL_STACK_SIZE 2048 // bytes of stack a thread gets unless it asks for a different size; a multiple of 8
#define KERNEL_TICK_MS 1       // time between timer interrupts
// The most entries kernel_thread_info() can return.
#define KERNEL_MAX_THREAD_INFO (KERNEL_MAX_THREADS + KERNEL_CORES)
// Bytes kept of a message's category and of its text, the end-of-string
// included. Anything longer is cut short.
#define KERNEL_MESSAGE_CATEGORY_SIZE 16
#define KERNEL_MESSAGE_TEXT_SIZE 100

typedef void (*thread_entry_t)(void *arg);

// What a thread is doing. A thread that a core is running stays THREAD_READY.
enum thread_state
{
    THREAD_UNUSED,     // slot is free; also what a thread becomes when it ends
    THREAD_READY,      // wants a core
    THREAD_SLEEPING,   // waiting for its wake-up time
    THREAD_BLOCKED,    // waiting for a mutex to be unlocked
    THREAD_OVERFLOWED, // stopped for good by the kernel, because it ran off the end of its stack
    THREAD_EXITING,    // killed; still leaving its core, so its stack is not yet reusable
};

// Ticks and idle ticks from the same instant, for a task manager.
struct kernel_load
{
    uint32_t ticks;
    uint32_t idle[KERNEL_CORES];
};

// A snapshot of one thread, for a task manager.
struct thread_info
{
    uint32_t id; // unique to this thread: a later thread never gets the same one
    const char *name;
    enum thread_state state;
    bool running; // a core is running it right now
    bool idle;    // one of the cores' idle threads, outside the application thread slots
    bool cancel_requested;
    int core;            // the core it is on, or was last on; -1 if it has not run yet
    uint64_t cpu_us;     // processor time it has used so far, in microseconds
    uint64_t cpu_wait_us; // total time ready but not running; zero for idle threads
    uint64_t age_us;     // time since creation, including sleeping and blocked time
    uint32_t stack_size; // bytes of stack it was given
    uint32_t stack_peak; // the most of that it has ever used; equal to stack_size means it overflowed
    uint32_t heap_bytes; // memory it holds from kernel_malloc()
};

struct thread
{
    void *sp;                // saved stack pointer while the thread is not running
    void *stack_limit;       // lowest address of its stack; NULL if the slot has no stack
    size_t stack_size;       // how many bytes of stack there are above that
    enum thread_state state; // see kernel.h
    uint32_t wake_tick;      // when a sleeping thread becomes ready again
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

    const char *name;
    uint32_t id;         // unique to this thread
    int last_core;       // the core that chose it most recently, or -1
    uint32_t run_start;  // when that core chose it, in microseconds
    uint64_t cpu_us;     // processor time used in all its earlier turns
    uint64_t cpu_wait_us; // time spent ready but not on a core
    uint64_t created_tick; // uptime_ticks when this thread was created
    uint32_t ready_since; // arch_micros() when it last became ready and not on a core
    uint32_t heap_bytes; // memory it holds from kernel_malloc()
};

// A mutex guards data that more than one thread uses: a thread locks it,
// uses the data, and unlocks it, and no other thread can be in between at
// the same time. A zero-initialised mutex (a static one, say) starts
// unlocked. Mutexes are for threads only, not interrupt handlers.
struct kernel_mutex
{
    struct thread *owner; // the thread holding it, or NULL when unlocked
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
    const char *chip;             // for example "RP2040"
    const char *core;             // for example "Cortex-M0+"
    const char *board;            // the board the firmware was built for, for example "pico"
    const char *serial;           // this board's own unique number, as hex digits
    const char *architecture;     // for example "ARMv6-M"
    uint32_t clock_hz;            // system clock frequency
    unsigned cores;               // processor cores running threads
    bool fpu;                     // hardware floating point
    uint32_t ram_bytes;           // SRAM, including the 8 KiB of scratch RAM
    uint32_t static_ram_bytes;    // fixed RAM from the start of SRAM through __end__, including dmesg
    uint32_t scratch_ram_bytes;   // the separate scratch RAM not used by the heap
    uint32_t flash_bytes;         // flash capacity configured for the board
    uint32_t firmware_bytes;      // size of the image in flash
    uint32_t reset_reason;        // raw watchdog REASON register at boot
    uint32_t watchdog_scratch[8]; // raw watchdog scratch registers at boot; 4-7 are reserved by the SDK
};

// The state of the heap, in bytes. `used` and `peak` count what threads
// asked for; each block really costs a little more, for bookkeeping.
struct heap_info
{
    uint32_t size;        // room available for the heap in total
    uint32_t used;        // in use: what threads hold from kernel_malloc(), plus thread stacks
    uint32_t stacks;      // how much of `used` is thread stacks
    uint32_t quarantined; // part of `stacks` retained after killing overflowed threads
    uint32_t peak;        // the highest `used` has ever been
    uint32_t dmesg_bytes; // fixed RAM reserved for the message ring, not part of `used`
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

static inline const char *thread_state_name(const struct thread_info *thread)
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

    case THREAD_OVERFLOWED:
        return "overflow";

    case THREAD_EXITING:
        return "exiting";

    default:
        return "?";
    }
}

// Create a thread. It starts at entry(arg) the first time it is given a
// core, and ends when entry returns or it calls thread_exit(). May be called
// before kernel_start() or from a running thread.
//
// The thread's stack is taken from the heap: KERNEL_STACK_SIZE bytes, or with
// thread_create_sized() the number asked for. The stack cannot grow, so it
// must be big enough for the deepest the thread ever goes. The task manager
// shows how much each thread has used.
//
// Returns NULL, creating nothing, if there is no memory for the stack or
// KERNEL_MAX_THREADS threads already exist.
struct thread *thread_create(const char *name, thread_entry_t entry, void *arg);
struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t stack_size);

// End the calling thread. Its slot becomes free for a new thread.
void thread_exit(void) __attribute__((noreturn));

// Stop a thread by its unique ID. Idle threads and already stopped threads
// cannot be killed. A running target leaves at its next context switch.
// An overflowed thread can be removed, but its stack is quarantined.
bool thread_kill(uint32_t id);
// Request that a thread exit at a safe point. It remains runnable and may
// clean up; use thread_kill() to force it if it does not cooperate.
bool thread_cancel(uint32_t id);
bool thread_cancelled(void);
bool thread_cancel_requested(uint32_t id);
// Includes idle threads and targets still leaving their core after a kill;
// overflowed threads are stopped and are not reported as live here.
bool thread_exists(uint32_t id);
uint32_t thread_current_id(void);
// True only for a core's idle thread; those threads cannot be killed.
bool thread_is_idle(uint32_t id);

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
unsigned kernel_thread_info(struct thread_info *info, unsigned max);

// Memory from the heap, for threads. Use these, not malloc() and free():
// a thread waiting its turn here gives up its core, and the kernel keeps
// count of who holds what. Not for use in interrupt handlers.
//
// The memory is charged to the thread that asked for it, until it is freed
// (by any thread) or that thread ends. A thread that ends without freeing
// its memory leaves it allocated; nothing reclaims it.
//
// kernel_malloc() returns NULL if there is not enough memory.
void *kernel_malloc(size_t size);
void kernel_free(void *memory);
void kernel_heap_info(struct heap_info *info);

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

// Ticks since kernel_start(), and how many of a core's ticks found it with
// no thread to run. Their ratio over a period gives that core's load.
uint32_t kernel_ticks(void);
uint32_t kernel_idle_ticks(unsigned core);
// Read the global tick and both cores' idle ticks together. The kernel lock
// makes this a single snapshot, without waiting for a thread.
void kernel_load_info(struct kernel_load *info);

bool kernel_started(void);

#endif
