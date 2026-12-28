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
static jmp_buf switched;
static bool leave;

void *arch_init_stack(void *top, void (*entry)(void *), void *arg)
{
    (void)entry;
    (void)arg;
    memset((uint8_t *)top - 84, 0x11, 84);
    return (uint8_t *)top - 84;
}

bool arch_sp_is_below(const void *sp, const void *limit)
{
    return sp < limit;
}

void arch_pend_switch(void)
{
    if (leave)
    {
        longjmp(switched, 1);
    }
}

void arch_start(void)
{
    abort();
}

unsigned arch_core(void)
{
    return core;
}

uint32_t arch_heap_size(void)
{
    return 200000;
}

void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used)
{
    *size = 2048;
    *used = core == arch_core() ? 128 : 0;
}

void arch_cpu_info(struct cpu_info *info)
{
    (void)info;
}

uint32_t arch_micros(void)
{
    static uint32_t t;
    return ++t;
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

static uint32_t create(const char *name)
{
    uint32_t id = process_create_sized(name, entry, NULL, 256);
    assert(id);
    return id;
}

static unsigned slot(uint32_t id)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (threads[i].id == id)
        {
            return i;
        }
    }

    assert(!"missing thread");
    return 0;
}

int main(void)
{
    uint32_t a = create("A");
    uint32_t b = create("B");
    assert(a != b && process_exists(a) && process_exists(b));
    assert(!process_exists(0) && !process_kill(0));
    assert(thread_current_id() == 0);

    uint32_t reserved = 0;
    for (unsigned i = 2; i < KERNEL_MAX_PROCESSES; i++)
    {
        reserved = process_create_sized("R", entry, NULL, 256);
        assert(reserved);
    }

    assert(!process_create_sized("R", entry, NULL, 256));
    assert(process_kill(reserved));
    for (unsigned i = 2; i < KERNEL_MAX_PROCESSES - 1; i++)
    {
        assert(process_kill(threads[i].id));
    }

    kernel_current[0] = &threads[0];
    threads[0].on_core = true;
    assert(thread_current_id() == a);
    core = 1;
    assert(process_kill(a));
    core = 0;
    assert(threads[0].state == PROCESS_EXITING && process_exists(a));
    assert(!process_kill(a));
    assert(kernel_pick_next() == &threads[1]);
    assert(threads[0].state == PROCESS_UNUSED && !process_exists(a));

    kernel_current[0] = NULL;
    threads[1].on_core = false;
    assert(process_kill(b));
    assert(!process_exists(b));
    assert(!process_kill(b));

    uint32_t c = create("C");
    assert(c != a && c != b);
    assert(process_kill(c));
    assert(!process_exists(c));

    uint32_t d = create("D");
    assert(process_kill(d));
    assert(!process_exists(d));

    uint32_t graceful = create("G");
    unsigned g_slot = slot(graceful);
    threads[g_slot].state = PROCESS_SLEEPING;
    assert(process_cancel(graceful) && process_cancel(graceful));
    assert(threads[g_slot].state == PROCESS_READY && threads[g_slot].cancel_requested);
    assert(process_exists(graceful) && process_cancel_requested(graceful));
    kernel_current[0] = &threads[g_slot];
    assert(process_cancelled());
    threads[g_slot].state = PROCESS_READY;
    thread_sleep(1000);
    assert(threads[g_slot].state == PROCESS_READY);
    kernel_current[0] = NULL;
    assert(process_kill(graceful) && !process_exists(graceful));

    uint32_t waiting = create("W");
    unsigned w_slot = slot(waiting);
    kernel_current[0] = &threads[w_slot];
    static struct kernel_semaphore semaphore;
    leave = true;
    if (!setjmp(switched))
    {
        kernel_semaphore_wait_cancelable(&semaphore);
    }

    leave = false;
    assert(threads[w_slot].state == PROCESS_BLOCKED);
    core = 1;
    assert(process_cancel(waiting));
    core = 0;
    assert(!kernel_semaphore_wait_cancelable(&semaphore));
    assert(process_cancelled());
    kernel_current[0] = NULL;
    assert(process_kill(waiting));

    uint32_t mutex_waiter = create("M");
    unsigned m_slot = slot(mutex_waiter);
    kernel_current[0] = &threads[m_slot];
    static struct kernel_mutex mutex;
    mutex.owner = &idle[0];
    leave = true;
    if (!setjmp(switched))
    {
        kernel_mutex_lock_cancelable(&mutex);
    }

    leave = false;
    assert(threads[m_slot].state == PROCESS_BLOCKED);
    core = 1;
    assert(process_cancel(mutex_waiter));
    core = 0;
    assert(!kernel_mutex_lock_cancelable(&mutex));
    assert(mutex.owner == &idle[0]);
    kernel_current[0] = NULL;
    assert(process_kill(mutex_waiter));

    uint32_t h = create("H");
    unsigned h_slot = slot(h);
    kernel_current[0] = &threads[h_slot];
    threads[h_slot].on_core = true;
    core = 0;
    kernel_mutex_lock(&heap_mutex);
    assert(threads[h_slot].heap_operation);
    core = 1;
    assert(process_kill(h) && threads[h_slot].cancel_pending);
    assert(process_exists(h) && threads[h_slot].state == PROCESS_READY);
    core = 0;
    kernel_mutex_unlock(&heap_mutex);
    leave = true;
    if (!setjmp(switched))
    {
        heap_operation_end();
        assert(!"heap operation did not finish cancellation");
    }

    leave = false;
    assert(!process_exists(h) && !threads[h_slot].heap_operation);
    kernel_current[0] = NULL;

    uint32_t overflow = create("O");
    unsigned overflow_slot = slot(overflow);
    kernel_current[0] = &threads[overflow_slot];
    threads[overflow_slot].on_core = true;
    ((uint8_t *)threads[overflow_slot].stack_limit)[0] = 0;
    kernel_pick_next();
    assert(threads[overflow_slot].state == PROCESS_UNUSED);
    assert(!process_exists(overflow));
    assert(!process_kill(overflow));
    assert(threads[overflow_slot].stack_limit);
    struct heap_info heap;
    kernel_heap_info(&heap);
    assert(!threads[overflow_slot].stack_limit);
    assert(!process_kill(overflow));
    kernel_current[0] = NULL;

    init_thread(&idle[0], "idle0", idle_stack[0], sizeof idle_stack[0], entry, NULL);
    assert(process_exists(idle[0].id));
    assert(!process_kill(idle[0].id));
    assert(!process_cancel(idle[0].id));

    uint32_t e = create("E");
    unsigned e_slot = slot(e);
    kernel_current[1] = &threads[e_slot];
    threads[e_slot].on_core = true;
    core = 1;
    assert(thread_current_id() == e);
    core = 0;
    assert(process_kill(e));
    core = 1;
    assert(threads[e_slot].state == PROCESS_EXITING);
    assert(kernel_pick_next() == &idle[1]);
    assert(!process_exists(e));

    uint32_t f = create("F");
    unsigned f_slot = slot(f);
    kernel_current[1] = &threads[f_slot];
    threads[f_slot].on_core = true;
    assert(thread_current_id() == f);
    leave = true;
    if (!setjmp(switched))
    {
        process_kill(f);
        assert(!"self kill did not switch away");
    }

    leave = false;
    assert(!process_exists(f));

    uint32_t service = kernel_service_create("service", entry, NULL, 256);
    assert(service && kernel_process_service(service));
    assert(!process_kill(service) && !process_cancel(service));

    puts("kernel kill tests passed");
    return 0;
}
