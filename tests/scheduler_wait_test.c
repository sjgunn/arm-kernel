#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/kernel.c"

static unsigned core;
static uint32_t now;
static uint8_t stack_a[256], stack_b[256], stack_c[256], stack_d[256], stack_idle[128];

void *arch_init_stack(void *top, void (*entry)(void *), void *arg) { (void)entry; (void)arg; return top; }
bool arch_sp_is_below(const void *sp, const void *limit) { (void)sp; (void)limit; return false; }
void arch_pend_switch(void) {}
void arch_start(void) { abort(); }
unsigned arch_core(void) { return core; }
uint32_t arch_heap_size(void) { return 0; }
void arch_cpu_info(struct cpu_info *info) { (void)info; }
uint32_t arch_micros(void) { return now; }
void arch_idle(void) {}
void arch_wake_cores(void) {}
uint32_t arch_lock(void) { return 0; }
void arch_unlock(uint32_t previous) { (void)previous; }

static void entry(void *arg) { (void)arg; }

static struct thread_info snapshot(uint32_t id)
{
    struct thread_info info[KERNEL_MAX_THREAD_INFO];
    unsigned count = kernel_thread_info(info, KERNEL_MAX_THREAD_INFO);
    for (unsigned i = 0; i < count; i++)
        if (info[i].id == id) return info[i];
    assert(!"missing thread");
    return (struct thread_info){0};
}

int main(void)
{
    memset(stack_a, STACK_FILL, sizeof stack_a);
    memset(stack_b, STACK_FILL, sizeof stack_b);
    memset(stack_c, STACK_FILL, sizeof stack_c);
    memset(stack_d, STACK_FILL, sizeof stack_d);
    memset(stack_idle, STACK_FILL, sizeof stack_idle);

    now = 100;
    init_thread(&threads[0], "A", stack_a, sizeof stack_a, entry, NULL);
    assert(threads[0].ready_waiting && threads[0].ready_since == 100);
    now = 500;
    assert(snapshot(threads[0].id).cpu_wait_us == 400);

    now = 700;
    assert(kernel_pick_next() == &threads[0]);
    assert(!threads[0].ready_waiting && threads[0].cpu_wait_us == 600);
    now = 900;
    assert(snapshot(threads[0].id).cpu_wait_us == 600); // running is not ready wait

    init_thread(&threads[1], "B", stack_b, sizeof stack_b, entry, NULL);
    now = 1000;
    assert(kernel_pick_next() == &threads[1]);
    assert(threads[0].ready_waiting && threads[0].ready_since == 1000);
    assert(threads[1].cpu_wait_us == 100);
    now = 1400;
    assert(snapshot(threads[0].id).cpu_wait_us == 1000);
    assert(snapshot(threads[1].id).cpu_wait_us == 100);

    // Blocking and sleeping do not add time; only becoming ready again does.
    now = 1400;
    init_thread(&threads[2], "C", stack_c, sizeof stack_c, entry, NULL);
    threads[2].ready_waiting = false;
    threads[2].state = THREAD_BLOCKED;
    int object;
    threads[2].waiting_for = &object;
    now = 1800;
    assert(snapshot(threads[2].id).cpu_wait_us == 0);
    assert(wake_waiters(&object));
    assert(threads[2].ready_waiting && threads[2].ready_since == 1800);
    now = 1900;
    assert(snapshot(threads[2].id).cpu_wait_us == 100);

    threads[2].ready_waiting = false;
    threads[2].state = THREAD_SLEEPING;
    now = 2100;
    assert(snapshot(threads[2].id).cpu_wait_us == 0);
    assert(thread_cancel(threads[2].id));
    assert(threads[2].ready_waiting && threads[2].ready_since == 2100);
    now = 2200;
    assert(snapshot(threads[2].id).cpu_wait_us == 100);

    threads[2].ready_waiting = false;
    threads[2].state = THREAD_SLEEPING;
    threads[2].wake_tick = ticks;
    now = 2300;
    kernel_tick();
    assert(threads[2].ready_waiting && threads[2].ready_since == 2300);

    // Idle threads never report ready wait, even if a timestamp was set.
    init_thread(&idle[0], "idle0", stack_idle, sizeof stack_idle, idle_thread, NULL);
    idle[0].cpu_wait_us = 999;
    assert(snapshot(idle[0].id).idle && snapshot(idle[0].id).cpu_wait_us == 0);
    assert(thread_is_idle(idle[0].id));
    assert(!thread_is_idle(threads[0].id) && !thread_is_idle(0) && !thread_is_idle(99999));

    threads[2].state = THREAD_OVERFLOWED;
    threads[2].ready_waiting = true;
    assert(snapshot(threads[2].id).cpu_wait_us == 0);

    struct thread wrap = {0};
    now = UINT32_MAX - 5;
    ready(&wrap, now);
    now = 5;
    stop_ready_wait(&wrap, now);
    assert(wrap.cpu_wait_us == 11);

    uptime_ticks = 100;
    init_thread(&threads[3], "D", stack_d, sizeof stack_d, entry, NULL);
    assert(threads[3].created_tick == 100);
    uptime_ticks = 150;
    assert(snapshot(threads[3].id).age_us == 50 * KERNEL_TICK_MS * 1000);
    ticks = UINT32_MAX;
    kernel_tick();
    assert(uptime_ticks == 151 && snapshot(threads[3].id).age_us == 51 * KERNEL_TICK_MS * 1000);

    puts("scheduler wait tests passed");
    return 0;
}
