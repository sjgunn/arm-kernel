// Portable half of the kernel: the thread table and the scheduling policy.
// Nothing in this file knows which CPU it is running on.

#include "kernel.h"

#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "arch.h"
#include "pico.h"

_Static_assert(offsetof(struct thread, sp) == ARCH_THREAD_SP_OFFSET, "struct thread layout must match arch.h");
_Static_assert(offsetof(struct thread, stack_limit) == ARCH_THREAD_STACK_LIMIT_OFFSET, "struct thread layout must match arch.h");
_Static_assert(KERNEL_STACK_SIZE % 8 == 0, "stack size must be a multiple of 8");

#define IDLE_STACK_SIZE 128
#define MIN_STACK_SIZE 128 // a smaller request is raised to this
#define DMESG_RING_BUFFER_SIZE 32000

// The table holds what the kernel knows about each thread. A thread's stack
// is not here: it is taken from the heap when the thread is created.
static struct thread threads[KERNEL_MAX_THREADS];

// A core runs its idle thread only when no thread in the table is ready.
// Idle threads live outside the table so that they never take a turn in the
// round-robin. There is one per core, so that both can be idle at once.
static struct thread idle[KERNEL_CORES];
static uint8_t idle_stack[KERNEL_CORES][IDLE_STACK_SIZE] __attribute__((aligned(8)));

// Slot of the table thread that ran most recently. The search for the next
// one begins just after it, so starting at the last slot makes the very first
// search begin at slot 0.
static unsigned last_slot = KERNEL_MAX_THREADS - 1;

static uint32_t ticks;                    // the kernel's clock: core 0's timer interrupts so far
static uint64_t uptime_ticks;             // does not wrap with ticks; for thread ages
static uint32_t idle_ticks[KERNEL_CORES]; // each core's timer interrupts that found it idle
// static uint32_t switch_count[KERNEL_CORES]; // each core's context switches

static uint32_t last_id; // the id given to the most recently created thread

// The message buffer is a ring. Messages are packed into it end to end, each
// taking only the room it needs, and it is used round and round: the byte at
// a position is kept at index (position % DMESG_RING_BUFFER_SIZE). A position
// counts bytes from the first message ever written, and only ever goes up.
// When there is no room for a new message, dmesg_start moves up past the
// oldest ones, and the new message overwrites them.
static uint8_t dmesg_ring_buffer[DMESG_RING_BUFFER_SIZE] = {0};
static uint64_t dmesg_start; // position of the oldest message still in the buffer
static uint64_t dmesg_end;   // position the next message will be written at

static bool started = false;

// What each message in the buffer begins with. The characters of its
// category follow, then those of its text; neither has an end-of-string.
struct message_header
{
    uint16_t size;           // bytes the whole message takes, this header included
    uint8_t severity;        // an enum severity
    uint8_t category_length; // characters of category; the rest of the message is text
    uint32_t tick;           // when it was written
};

_Static_assert(DMESG_RING_BUFFER_SIZE >= sizeof(struct message_header) + KERNEL_MESSAGE_CATEGORY_SIZE + KERNEL_MESSAGE_TEXT_SIZE,
               "the message buffer must have room for the longest message");

// A new stack is filled with this byte. Whatever part of it still holds the
// fill later on has never been used, which is how stack use is measured.
#define STACK_FILL 0xa5

// The lowest bytes of a stack are its guard. A thread that has written to
// them has reached the end of its stack, or gone past it.
#define STACK_GUARD_BYTES 16

// Every block from kernel_malloc() starts with one of these, just before the
// memory the caller sees, so that kernel_free() knows its size and whose
// count to reduce. Aligned so that the caller's memory is too.
struct heap_block
{
    struct thread *owner; // the thread that allocated it, or NULL
    uint32_t owner_id;    // that thread's id, in case its slot has a new thread by now
    uint32_t size;        // bytes the caller asked for
    uint32_t is_stack;    // nonzero if the kernel took it as a thread's stack
} __attribute__((aligned(8)));

static struct kernel_mutex heap_mutex; // one thread at a time in malloc() and free()
static uint32_t heap_used;
static uint32_t heap_peak;
static uint32_t heap_stack_bytes; // how much of heap_used is thread stacks
static uint32_t heap_quarantined; // part of heap_stack_bytes never returned to malloc

// The thread each core is running. NULL until that core's first switch.
struct thread *kernel_current[KERNEL_CORES];

// Checked each time a thread is switched out, when its stack pointer has
// just been saved. It cannot stop the overflow happening, only notice it
// within a time slice: by then the thread may already have written beyond
// its own stack.
static bool stack_overflowed(const struct thread *t)
{
    const uint8_t *guard = t->stack_limit;
    if (guard == NULL)
    {
        return false;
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

// Make every thread that is blocked waiting for `object` ready again, and say
// whether there were any. The caller holds the kernel lock.
static void ready(struct thread *t, uint32_t now)
{
    t->state = THREAD_READY;
    if (!t->ready_waiting)
    {
        t->ready_waiting = true;
        t->ready_since = now;
    }
}

static void stop_ready_wait(struct thread *t, uint32_t now)
{
    if (t->ready_waiting)
    {
        t->cpu_wait_us += (uint32_t)(now - t->ready_since);
        t->ready_waiting = false;
    }
}

static bool wake_waiters(const void *object)
{
    bool woke = false;
    uint32_t now = 0;
    for (unsigned slot = 0; slot < KERNEL_MAX_THREADS; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->state == THREAD_BLOCKED && t->waiting_for == object)
        {
            if (!woke)
                now = arch_micros();
            ready(t, now);
            woke = true;
        }
    }
    return woke;
}

// The calling thread. Only meaningful while holding the kernel lock:
// otherwise the thread could be switched out, and resume on the other core,
// between finding its core and using the answer.
static struct thread *self(void)
{
    return kernel_current[arch_core()];
}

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
        thread_exit();
    }
}

static void quarantine_stack(struct thread *t)
{
    if (t->stack_limit)
    {
        heap_quarantined += t->stack_size;
        t->stack_limit = NULL;
    }
}

static void init_thread(struct thread *t, const char *name, uint8_t *stack, size_t stack_size, thread_entry_t entry, void *arg)
{
    t->name = name;
    if (++last_id == 0)
    {
        ++last_id;
    }
    t->id = last_id;
    t->last_core = -1;
    t->cpu_us = 0;
    t->cpu_wait_us = 0;
    t->created_tick = uptime_ticks;
    t->ready_since = 0;
    t->ready_waiting = false;
    t->heap_bytes = 0;
    t->heap_operation = false;
    t->cancel_pending = false;
    t->cancel_requested = false;
    t->stack_limit = stack;
    t->stack_size = stack_size;
    t->sp = arch_init_stack(stack + stack_size, entry, arg);
    ready(t, arch_micros());
}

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

void thread_exit(void)
{
    // From here on no scheduler chooses this thread again. Its slot and
    // stack stay reserved until the switch below has moved off this stack,
    // which is when kernel_pick_next() clears on_core. The stack is given
    // back to the heap some time after that, by free_ended_stacks().
    uint32_t lock = arch_lock();
    self()->state = THREAD_UNUSED;
    self()->ready_waiting = false;
    arch_unlock(lock);
    arch_pend_switch();

    panic("thread_exit: a thread ran again after ending");
}

bool thread_kill(uint32_t id)
{
    if (!id)
    {
        return false;
    }
    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        struct thread *t = &threads[i];
        if (t->id != id || t->state == THREAD_UNUSED || t->state == THREAD_EXITING)
        {
            continue;
        }
        if (t->state == THREAD_OVERFLOWED)
        {
            quarantine_stack(t);
            t->state = THREAD_UNUSED;
            t->ready_waiting = false;
            arch_unlock(lock);
            return true;
        }
        if (t->heap_operation)
        {
            t->cancel_pending = true;
            arch_unlock(lock);
            return true;
        }
        if (t == self())
        {
            arch_unlock(lock);
            thread_exit();
        }
        t->state = t->on_core ? THREAD_EXITING : THREAD_UNUSED;
        t->ready_waiting = false;
        arch_unlock(lock);
        arch_wake_cores();
        return true;
    }
    arch_unlock(lock);
    return false;
}

bool thread_cancel(uint32_t id)
{
    if (!id)
        return false;
    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        struct thread *t = &threads[i];
        if (t->id != id || t->state == THREAD_UNUSED || t->state == THREAD_EXITING)
            continue;
        if (t->state == THREAD_OVERFLOWED)
        {
            quarantine_stack(t);
            t->state = THREAD_UNUSED;
            t->ready_waiting = false;
            arch_unlock(lock);
            return true;
        }
        if (t->cancel_requested)
        {
            arch_unlock(lock);
            return true;
        }
        t->cancel_requested = true;
        if (t->state == THREAD_SLEEPING || t->state == THREAD_BLOCKED)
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

bool thread_cancelled(void)
{
    uint32_t lock = arch_lock();
    struct thread *t = self();
    bool cancelled = t && t->cancel_requested;
    arch_unlock(lock);
    return cancelled;
}

bool thread_cancel_requested(uint32_t id)
{
    if (!id)
        return false;
    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        if (threads[i].id == id && threads[i].state != THREAD_UNUSED)
        {
            bool requested = threads[i].cancel_requested;
            arch_unlock(lock);
            return requested;
        }
    }
    arch_unlock(lock);
    return false;
}

bool thread_exists(uint32_t id)
{
    if (!id)
    {
        return false;
    }
    uint32_t lock = arch_lock();
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        if (threads[i].id == id && threads[i].state != THREAD_UNUSED && threads[i].state != THREAD_OVERFLOWED)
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

uint32_t thread_current_id(void)
{
    uint32_t lock = arch_lock();
    struct thread *t = self();
    uint32_t id = t ? t->id : 0;
    arch_unlock(lock);
    return id;
}

bool thread_is_idle(uint32_t id)
{
    if (!id)
        return false;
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

void kernel_start(void)
{
    static const char *const idle_name[KERNEL_CORES] = {"idle0", "idle1"};
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        memset(idle_stack[core], STACK_FILL, IDLE_STACK_SIZE);
        init_thread(&idle[core], idle_name[core], idle_stack[core], IDLE_STACK_SIZE, idle_thread, NULL);
        idle[core].ready_waiting = false;
    }

    kernel_message_text("kernel", SEVERITY_NORMAL, "started");

    arch_start();
    started = true;
}

void thread_yield(void)
{
    arch_pend_switch();
}

void thread_sleep(uint32_t ms)
{
    uint32_t lock = arch_lock();
    if (self()->cancel_requested)
    {
        arch_unlock(lock);
        return;
    }
    self()->wake_tick = ticks + ms / KERNEL_TICK_MS;
    self()->state = THREAD_SLEEPING;
    arch_unlock(lock);

    // Not ready any more, so this returns only after kernel_tick() wakes us
    arch_pend_switch();
}

void kernel_mutex_lock(struct kernel_mutex *m)
{
    for (;;)
    {
        uint32_t lock = arch_lock();
        if (m->owner == NULL)
        {
            m->owner = self();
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
        self()->state = THREAD_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

bool kernel_mutex_lock_cancelable(struct kernel_mutex *m)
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
            arch_unlock(lock);
            return true;
        }
        t->waiting_for = m;
        t->state = THREAD_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

void kernel_mutex_unlock(struct kernel_mutex *m)
{
    uint32_t lock = arch_lock();
    if (m->owner != self())
    {
        const char *name = self()->name;
        arch_unlock(lock);
        panic("kernel_mutex_unlock: '%s' does not hold this mutex", name);
    }
    m->owner = NULL;

    // Wake every thread that was waiting for this mutex. Each tries again
    // when its turn comes; the first to run takes it and the rest block again.
    bool woke = wake_waiters(m);
    arch_unlock(lock);
    if (woke)
    {
        arch_wake_cores();
    }
}

void kernel_semaphore_wait(struct kernel_semaphore *s)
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
        self()->state = THREAD_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

bool kernel_semaphore_wait_cancelable(struct kernel_semaphore *s)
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
        t->state = THREAD_BLOCKED;
        arch_unlock(lock);
        arch_pend_switch();
    }
}

bool kernel_semaphore_try_wait(struct kernel_semaphore *s)
{
    uint32_t lock = arch_lock();
    bool available = s->count > 0;
    if (available)
        s->count--;
    arch_unlock(lock);
    return available;
}

// Safe in an interrupt handler: it only takes the kernel lock, which is held
// with interrupts off, so a handler can never find its own core holding it.
void kernel_semaphore_signal(struct kernel_semaphore *s)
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

// Take a block from the heap and count it. A thread's stack is not charged
// to the thread that asked for it to be created.
static void *heap_take(size_t size, bool is_stack)
{
    kernel_mutex_lock(&heap_mutex);
    struct heap_block *block = malloc(sizeof *block + size);
    kernel_mutex_unlock(&heap_mutex);
    if (block == NULL)
    {
        heap_operation_end();
        return NULL;
    }

    uint32_t lock = arch_lock();
    block->size = size;
    block->is_stack = is_stack;
    block->owner = is_stack ? NULL : self(); // also NULL if called before kernel_start()
    block->owner_id = 0;
    if (block->owner != NULL)
    {
        block->owner_id = block->owner->id;
        block->owner->heap_bytes += size;
    }
    if (is_stack)
    {
        heap_stack_bytes += size;
    }
    heap_used += size;
    if (heap_used > heap_peak)
    {
        heap_peak = heap_used;
    }
    arch_unlock(lock);

    heap_operation_end();
    return block + 1;
}

void kernel_free(void *memory)
{
    if (memory == NULL)
    {
        return;
    }
    struct heap_block *block = (struct heap_block *)memory - 1;

    kernel_mutex_lock(&heap_mutex);
    uint32_t lock = arch_lock();
    heap_used -= block->size;
    if (block->is_stack)
    {
        heap_stack_bytes -= block->size;
    }
    // Take it off its owner's count, unless that thread has ended and its
    // slot now belongs to a different thread.
    if (block->owner != NULL && block->owner->id == block->owner_id)
    {
        block->owner->heap_bytes -= block->size;
    }
    arch_unlock(lock);

    free(block);
    kernel_mutex_unlock(&heap_mutex);
    heap_operation_end();
}

// A thread cannot free its own stack when it ends, because it is still
// standing on it. So the stacks of ended threads are given back here, by
// whichever thread next asks the kernel about memory. A stack is ready to go
// once its thread has ended and its core has switched away from it.
static void free_ended_stacks(void)
{
    for (;;)
    {
        void *stack = NULL;
        uint32_t lock = arch_lock();
        for (unsigned slot = 0; slot < KERNEL_MAX_THREADS && stack == NULL; slot++)
        {
            struct thread *t = &threads[slot];
            if (t->state == THREAD_UNUSED && !t->on_core && t->stack_limit != NULL)
            {
                stack = t->stack_limit;
                t->stack_limit = NULL;
            }
        }
        arch_unlock(lock);

        if (stack == NULL)
        {
            return;
        }
        kernel_free(stack); // not while locked: this can wait for another thread
    }
}

void *kernel_malloc(size_t size)
{
    free_ended_stacks();
    return heap_take(size, false);
}

void kernel_heap_info(struct heap_info *info)
{
    free_ended_stacks();

    uint32_t lock = arch_lock();
    info->used = heap_used;
    info->peak = heap_peak;
    info->stacks = heap_stack_bytes;
    info->quarantined = heap_quarantined;
    arch_unlock(lock);
    info->dmesg_bytes = sizeof dmesg_ring_buffer;
    info->size = arch_heap_size();
}

struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t stack_size)
{
    if (stack_size < MIN_STACK_SIZE)
    {
        stack_size = MIN_STACK_SIZE;
    }

    stack_size = (stack_size + 7) & ~(size_t)7; // the CPU needs the top of a stack 8-byte aligned

    // The stack is taken and filled before locking, so that the lock is only
    // held for the quick part.
    free_ended_stacks();
    uint8_t *stack = heap_take(stack_size, true);
    if (stack == NULL)
    {
        return NULL;
    }
    memset(stack, STACK_FILL, stack_size);

    // Locked while searching and filling the table: otherwise another thread
    // could claim the same slot, or a scheduler could see a slot that is only
    // half set up. A slot whose last thread is still on a core is not free
    // yet, because that thread is still using its stack.
    uint32_t lock = arch_lock();
    struct thread *available = NULL;
    unsigned free_slots = 0;
    for (unsigned slot = 0; slot < KERNEL_MAX_THREADS; slot++)
    {
        struct thread *t = &threads[slot];
        if (t->state == THREAD_UNUSED && !t->on_core)
        {
            if (!available)
                available = t;
            free_slots++;
        }
    }

    if (available)
    {
        void *old_stack = available->stack_limit;
        init_thread(available, name, stack, stack_size, entry, arg);
        arch_unlock(lock);
        arch_wake_cores();
        kernel_free(old_stack);
        return available;
    }
    arch_unlock(lock);

    kernel_free(stack);
    return NULL;
}

struct thread *thread_create(const char *name, thread_entry_t entry, void *arg)
{
    return thread_create_sized(name, entry, arg, KERNEL_STACK_SIZE);
}

// How much of a stack has ever been used: everything above the part at the
// bottom that still holds the fill.
static uint32_t stack_peak(const uint8_t *bottom, uint32_t size)
{
    uint32_t untouched = 0;
    const uint32_t fill = (uint32_t)STACK_FILL * 0x01010101u;
    while (untouched + sizeof fill <= size)
    {
        uint32_t word;
        memcpy(&word, bottom + untouched, sizeof word);
        if (word != fill)
            break;
        untouched += sizeof word;
    }
    while (untouched < size && bottom[untouched] == STACK_FILL)
    {
        untouched++;
    }
    return size - untouched;
}

unsigned kernel_thread_info(struct thread_info *info, unsigned max)
{
    const uint8_t *stack_bottom[KERNEL_MAX_THREAD_INFO];
    unsigned count = 0;

    // Stack blocks must not be freed or reused while we scan them below.
    kernel_mutex_lock(&heap_mutex);
    // Locked so that the whole snapshot is of one instant
    uint32_t lock = arch_lock();
    uint32_t now = arch_micros();
    for (unsigned i = 0; i < KERNEL_MAX_THREADS + KERNEL_CORES && count < max; i++)
    {
        const struct thread *t = i < KERNEL_MAX_THREADS ? &threads[i] : &idle[i - KERNEL_MAX_THREADS];
        if (t->state == THREAD_UNUSED || t->stack_limit == NULL)
        {
            continue;
        }
        info[count].id = t->id;
        info[count].name = t->name;
        info[count].idle = i >= KERNEL_MAX_THREADS;
        info[count].state = t->state;
        info[count].running = t->on_core;
        info[count].cancel_requested = t->cancel_requested;
        info[count].core = t->last_core;
        info[count].cpu_us = t->cpu_us;
        info[count].cpu_wait_us = 0;
        info[count].age_us = (uptime_ticks - t->created_tick) * KERNEL_TICK_MS * 1000;
        if (!info[count].idle)
        {
            info[count].cpu_wait_us = t->cpu_wait_us;
            if (t->state == THREAD_READY && !t->on_core && t->ready_waiting)
                info[count].cpu_wait_us += (uint32_t)(now - t->ready_since);
        }
        if (t->on_core)
        {
            // Include the turn it is in the middle of
            info[count].cpu_us += (uint32_t)(now - t->run_start);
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
    kernel_mutex_unlock(&heap_mutex);
    heap_operation_end();
    return count;
}

void kernel_cpu_info(struct cpu_info *info)
{
    arch_cpu_info(info);
    info->cores = KERNEL_CORES;
}

// Copy bytes into the ring, starting at a position. The ring has no end: a
// copy that reaches the last byte of the buffer carries on at its first.
static void ring_write(uint64_t position, const void *data, size_t size)
{
    const uint8_t *bytes = data;
    size_t index = (size_t)(position % DMESG_RING_BUFFER_SIZE);
    for (size_t i = 0; i < size; i++)
    {
        dmesg_ring_buffer[index] = bytes[i];
        if (++index == DMESG_RING_BUFFER_SIZE)
        {
            index = 0;
        }
    }
}

// The same, copying out of the ring.
static void ring_read(uint64_t position, void *data, size_t size)
{
    uint8_t *bytes = data;
    size_t index = (size_t)(position % DMESG_RING_BUFFER_SIZE);
    for (size_t i = 0; i < size; i++)
    {
        bytes[i] = dmesg_ring_buffer[index];
        if (++index == DMESG_RING_BUFFER_SIZE)
        {
            index = 0;
        }
    }
}

// The length of a string, or `limit` if it is longer than that.
static size_t length_up_to(const char *text, size_t limit)
{
    size_t length = 0;
    while (length < limit && text[length])
    {
        length++;
    }
    return length;
}

void kernel_message_text(const char *category, enum severity severity, const char *message)
{
    size_t category_length = length_up_to(category, KERNEL_MESSAGE_CATEGORY_SIZE - 1);
    size_t text_length = length_up_to(message, KERNEL_MESSAGE_TEXT_SIZE - 1);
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

    if (!started)
    {
        printf("%s\n", message);
    }

    arch_unlock(lock);
}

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

void kernel_message(const char *category, enum severity severity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    kernel_messagev(category, severity, format, args);
    va_end(args);
}

bool kernel_message_read(uint64_t *position, struct message_info *info)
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

uint32_t kernel_ticks(void)
{
    return ticks;
}

uint32_t kernel_idle_ticks(unsigned core)
{
    return idle_ticks[core];
}

void kernel_load_info(struct kernel_load *info)
{
    uint32_t lock = arch_lock();
    info->ticks = ticks;
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        info->idle[core] = idle_ticks[core];
    }
    arch_unlock(lock);
}

// Called from each core's timer interrupt, once every KERNEL_TICK_MS.
void kernel_tick(void)
{
    bool woke = false;
    uint32_t lock = arch_lock();
    unsigned core = arch_core();
    if (kernel_current[core] == &idle[core])
    {
        idle_ticks[core]++;
    }

    // Both cores tick at the same rate, so only one of them keeps the time.
    if (core == 0)
    {
        ticks++;
        uptime_ticks++;
        uint32_t now = 0;
        for (unsigned slot = 0; slot < KERNEL_MAX_THREADS; slot++)
        {
            struct thread *t = &threads[slot];
            // Signed difference, so this still works when the tick counter wraps
            if (t->state == THREAD_SLEEPING && (int32_t)(ticks - t->wake_tick) >= 0)
            {
                if (!woke)
                    now = arch_micros();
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

// Called from each core's context switch to choose what that core runs next.
// By now the switch has saved the registers of the thread the core was
// running, so that thread is released for the other core to take.
//
// Round robin: the first ready thread after the one that ran last, wrapping
// around the table, skipping any thread the other core is on. The thread
// that ran last is checked last, so it runs again only if no other thread is
// ready. If none is ready at all, the core runs its idle thread.
struct thread *kernel_pick_next(void)
{
    uint32_t lock = arch_lock();
    unsigned core = arch_core();
    uint32_t now = arch_micros();
    struct thread *next = &idle[core];

    if (kernel_current[core] != NULL)
    {
        // Charge the outgoing thread for the turn it has just had
        kernel_current[core]->cpu_us += (uint32_t)(now - kernel_current[core]->run_start);
        kernel_current[core]->on_core = false;
        if (kernel_current[core] != &idle[core] && kernel_current[core]->state == THREAD_READY)
            ready(kernel_current[core], now);

        if (kernel_current[core]->state == THREAD_EXITING)
        {
            kernel_current[core]->state = THREAD_UNUSED;
        }

        // A thread that has overflowed its stack never runs again, and its
        // slot is never reused, since the stack around it can't be trusted.
        if (stack_overflowed(kernel_current[core]))
        {
            kernel_current[core]->state = THREAD_OVERFLOWED;
            kernel_current[core]->ready_waiting = false;
        }
    }

    for (unsigned i = 1; i <= KERNEL_MAX_THREADS; i++)
    {
        unsigned slot = (last_slot + i) % KERNEL_MAX_THREADS;
        if (threads[slot].state == THREAD_READY && !threads[slot].on_core)
        {
            last_slot = slot;
            next = &threads[slot];
            break;
        }
    }

    stop_ready_wait(next, now);
    next->on_core = true;
    next->last_core = (int)core;
    next->run_start = now;
    kernel_current[core] = next;
    arch_unlock(lock);
    return next;
}

bool kernel_started(void)
{
    return started;
}
