#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "../src/kernel.c"

bool arch_spi_dma_open(unsigned bus)
{
    (void)bus;
    return false;
}

bool arch_spi_dma_start(unsigned bus, const uint16_t *data, size_t pixels)
{
    (void)bus;
    (void)data;
    (void)pixels;
    return false;
}

void arch_spi_dma_close(unsigned bus)
{
    (void)bus;
}

static unsigned core;
static uint32_t now;
static uint32_t kernel_stack_used[KERNEL_CORES] = {128, 64};
static uint8_t stack_a[256], stack_b[256], stack_c[256], stack_d[256], stack_idle[128];
static jmp_buf start_return;

void *arch_init_stack(void *top, void (*entry)(void *), void *arg)
{
    (void)entry;
    (void)arg;
    return top;
}

bool arch_sp_is_below(const void *sp, const void *limit)
{
    (void)sp;
    (void)limit;
    return false;
}

void arch_pend_switch(void)
{
}

void arch_start(void)
{
    assert(kernel_started());
    assert(idle[0].id && idle[1].id && idle[0].id != idle[1].id);
    assert(idle[0].privileged && idle[1].privileged);
    assert(kernel_current[0] == NULL && kernel_current[1] == NULL);
    assert(idle[0].stack_limit == idle_stack[0] && idle[1].stack_limit == idle_stack[1]);
    longjmp(start_return, 1);
}

unsigned arch_core(void)
{
    return core;
}

uint32_t arch_heap_size(void)
{
    return 0;
}

void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used)
{
    *size = 2048;
    *used = core == arch_core() ? kernel_stack_used[core] : 0;
}

void arch_cpu_info(struct cpu_info *info)
{
    (void)info;
}

uint32_t arch_micros(void)
{
    return now;
}

void arch_idle(void)
{
}

void arch_wake_cores(void)
{
}

bool arch_privileged(void)
{
    return true;
}

void arch_set_privilege(bool privileged)
{
    (void)privileged;
}

void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size)
{
    (void)stack;
    (void)stack_size;
    (void)heap;
    (void)heap_size;
}

bool arch_flash_contains(uintptr_t address, size_t size)
{
    (void)address;
    (void)size;
    return true;
}

void arch_usbboot(void)
{
    abort();
}

uint32_t arch_pio_open(const struct kernel_pio_config *config)
{
    (void)config;
    return 0;
}

bool arch_pio_read(uint32_t handle, uint32_t *value)
{
    (void)handle;
    (void)value;
    return false;
}

bool arch_pio_close(uint32_t handle)
{
    (void)handle;
    return false;
}

uint32_t arch_spi_init(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

bool arch_spi_deinit(unsigned bus)
{
    (void)bus;
    return false;
}

uint32_t arch_spi_set_baudrate(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

uint32_t arch_spi_get_baudrate(unsigned bus)
{
    (void)bus;
    return 0;
}

uint32_t arch_i2c_init(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

bool arch_gpio_irq_open(unsigned pin, uint32_t events)
{
    (void)pin;
    (void)events;
    return false;
}

void arch_gpio_irq_close(unsigned pin, uint32_t events)
{
    (void)pin;
    (void)events;
}

int32_t arch_alarm_schedule(uint32_t period, uint32_t token)
{
    (void)period;
    (void)token;
    return 1;
}

void arch_alarm_cancel(int32_t id)
{
    (void)id;
}

uintptr_t arch_syscall(enum kernel_syscall n, uintptr_t a, uintptr_t b, uintptr_t c)
{
    (void)n;
    (void)a;
    (void)b;
    (void)c;
    abort();
}

uint32_t arch_lock(void)
{
    return 0;
}

void arch_unlock(uint32_t previous)
{
    (void)previous;
}

uint32_t arch_heap_lock(void)
{
    return 0;
}

void arch_heap_unlock(uint32_t previous)
{
    (void)previous;
}

static void entry(void *arg)
{
    (void)arg;
}

static struct process_info snapshot(uint32_t id)
{
    struct process_info info[KERNEL_MAX_PROCESS_INFO];
    unsigned count = kernel_process_info(info, KERNEL_MAX_PROCESS_INFO);
    for (unsigned i = 0; i < count; i++)
    {
        if (info[i].id == id)
        {
            return info[i];
        }
    }

    assert(!"missing thread");
    return (struct process_info){0};
}

int main(void)
{
    struct heap_info heap;
    kernel_heap_info(&heap);
    assert(heap.kernel_stack_size == 4096 && heap.kernel_stack_peak == 128);
    core = 1;
    kernel_tick();
    core = 0;
    kernel_heap_info(&heap);
    assert(heap.kernel_stack_peak == 192);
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
    assert(snapshot(threads[0].id).cpu_us_core[0] == 300);
    assert(snapshot(threads[0].id).cpu_us_core[1] == 0);
    now = 1400;
    assert(snapshot(threads[0].id).cpu_wait_us == 1000);
    assert(snapshot(threads[1].id).cpu_wait_us == 100);

    // Blocking and sleeping do not add time; only becoming ready again does.
    now = 1400;
    init_thread(&threads[2], "C", stack_c, sizeof stack_c, entry, NULL);
    threads[2].ready_waiting = false;
    threads[2].state = PROCESS_BLOCKED;
    int object;
    threads[2].waiting_for = &object;
    now = 1800;
    assert(snapshot(threads[2].id).cpu_wait_us == 0);
    assert(wake_waiters(&object));
    assert(threads[2].ready_waiting && threads[2].ready_since == 1800);
    now = 1900;
    assert(snapshot(threads[2].id).cpu_wait_us == 100);

    threads[2].ready_waiting = false;
    threads[2].state = PROCESS_SLEEPING;
    now = 2100;
    assert(snapshot(threads[2].id).cpu_wait_us == 0);
    assert(process_cancel(threads[2].id));
    assert(threads[2].ready_waiting && threads[2].ready_since == 2100);
    now = 2200;
    assert(snapshot(threads[2].id).cpu_wait_us == 100);

    threads[2].ready_waiting = false;
    threads[2].state = PROCESS_SLEEPING;
    threads[2].wake_tick = ticks;
    now = 2300;
    kernel_tick();
    assert(threads[2].ready_waiting && threads[2].ready_since == 2300);

    // Idle threads never report ready wait, even if a timestamp was set.
    init_thread(&idle[0], "idle0", stack_idle, sizeof stack_idle, idle_thread, NULL);
    idle[0].cpu_wait_us = 999;
    assert(snapshot(idle[0].id).idle && snapshot(idle[0].id).cpu_wait_us == 0);
    assert(kernel_is_idle(idle[0].id));
    assert(!kernel_is_idle(threads[0].id) && !kernel_is_idle(0) && !kernel_is_idle(99999));
    kernel_current[0] = &idle[0];
    idle[0].on_core = true;
    idle[0].cpu_us = 1000;
    idle[0].run_start = now;
    now += 500;
    struct kernel_load load;
    kernel_load_info(&load);
    assert(load.idle_us[0] == 1500 && load.idle_us[1] == 0);
    kernel_current[0] = NULL;
    idle[0].on_core = false;
    idle[0].cpu_us = 0;

    threads[2].state = PROCESS_EXITING;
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

    kernel_current[0] = NULL;
    kernel_current[1] = NULL;
    irq_queue_count = 0;
    normal_due[0] = normal_due[1] = false;
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        threads[i].state = PROCESS_UNUSED;
        threads[i].on_core = false;
        threads[i].irq_queued = false;
    }

    init_thread(&threads[0], "normal A", stack_a, sizeof stack_a, entry, NULL);
    init_thread(&threads[1], "irq B", stack_b, sizeof stack_b, entry, NULL);
    init_thread(&threads[2], "irq C", stack_c, sizeof stack_c, entry, NULL);
    init_thread(&threads[3], "normal D", stack_d, sizeof stack_d, entry, NULL);
    int first_irq, second_irq;
    threads[1].state = PROCESS_BLOCKED;
    threads[1].waiting_for = &second_irq;
    threads[2].state = PROCESS_BLOCKED;
    threads[2].waiting_for = &first_irq;
    last_slot = KERNEL_MAX_PROCESSES - 1;
    assert(wake_waiters_irq(&first_irq) && wake_waiters_irq(&second_irq));
    assert(irq_queue_count == 2 && threads[2].irq_queued && threads[1].irq_queued);
    assert(kernel_pick_next() == &threads[2]);
    assert(kernel_pick_next() == &threads[0]);
    assert(kernel_pick_next() == &threads[1]);
    assert(!irq_queue_count && !threads[2].irq_queued && !threads[1].irq_queued);

    kernel_current[0] = NULL;
    threads[0].on_core = false;
    threads[1].on_core = false;
    threads[2].on_core = false;
    normal_due[0] = false;
    threads[3].state = PROCESS_BLOCKED;
    threads[3].waiting_for = &first_irq;
    threads[3].on_core = true;
    assert(wake_waiters_irq(&first_irq) && irq_queue_count == 1);
    assert(kernel_pick_next() == &threads[1]);
    threads[3].on_core = false;
    assert(kernel_pick_next() == &threads[3]);

    kernel_current[0] = NULL;
    threads[0].on_core = false;
    threads[1].on_core = false;
    threads[3].on_core = false;
    irq_queue_push(&threads[0]);
    init_thread(&threads[0], "reused", stack_a, sizeof stack_a, entry, NULL);
    assert(irq_queue_pop() == NULL && !irq_queue_count && !threads[0].irq_queued);
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        threads[i].state = PROCESS_UNUSED;
        threads[i].on_core = false;
        threads[i].irq_queued = false;
    }

    assert(!kernel_started());
    kernel_current[0] = NULL;
    kernel_current[1] = NULL;
    if (setjmp(start_return) == 0)
    {
        kernel_start();
    }

    assert(kernel_started());

    puts("scheduler wait tests passed");
    return 0;
}
