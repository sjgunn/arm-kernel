#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/kernel.c"

static bool privileged = true;
static unsigned calls, switches;
static bool selected_privilege;
static unsigned alarm_period, alarm_token, alarm_cancelled;

void *arch_init_stack(void *top, void (*entry)(void *), void *arg)
{
    (void)entry;
    (void)arg;
    return (uint8_t *)top - 84;
}

bool arch_sp_is_below(const void *sp, const void *limit)
{
    return sp < limit;
}

void arch_pend_switch(void)
{
    switches++;
}

void arch_start(void)
{
    abort();
}

unsigned arch_core(void)
{
    return 0;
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
    *info = (struct cpu_info){.chip = "RP2350"};
}

uint32_t arch_micros(void)
{
    return 10;
}

void arch_idle(void)
{
}

void arch_wake_cores(void)
{
}

bool arch_privileged(void)
{
    return privileged;
}

void arch_set_privilege(bool value)
{
    selected_privilege = value;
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
    (void)size;
    return address != 0x1234;
}

void arch_usbboot(void)
{
    abort();
}

static bool pio_active, pio_available;
static uint32_t pio_value;
static unsigned pio_closes;

uint32_t arch_pio_open(const struct kernel_pio_config *config)
{
    assert(config && config->length && config->instructions);
    pio_active = true;
    return 1;
}

bool arch_pio_read(uint32_t handle, uint32_t *value)
{
    assert(handle == 1 && value);
    if (!pio_available)
    {
        return false;
    }

    *value = pio_value;
    pio_available = false;
    return true;
}

bool arch_pio_close(uint32_t handle)
{
    assert(handle == 1);
    pio_active = false;
    pio_closes++;
    return true;
}

static uint32_t spi_baud[2];
static bool dma_open[2], dma_started[2];
static unsigned dma_closes;
static const uint16_t *dma_data;
static size_t dma_pixels;

bool arch_spi_dma_open(unsigned bus)
{
    assert(bus < 2 && !dma_open[bus]);
    dma_open[bus] = true;
    return true;
}

bool arch_spi_dma_start(unsigned bus, const uint16_t *data, size_t pixels)
{
    assert(bus < 2 && dma_open[bus] && data && pixels);
    dma_started[bus] = true;
    dma_data = data;
    dma_pixels = pixels;
    return true;
}

void arch_spi_dma_close(unsigned bus)
{
    assert(bus < 2 && dma_open[bus]);
    dma_open[bus] = false;
    dma_started[bus] = false;
    dma_closes++;
}

uint32_t arch_spi_init(unsigned bus, uint32_t baudrate)
{
    if (bus > 1 || !baudrate)
    {
        return 0;
    }

    spi_baud[bus] = baudrate;
    return baudrate;
}

bool arch_spi_deinit(unsigned bus)
{
    if (bus > 1 || !spi_baud[bus])
    {
        return false;
    }

    spi_baud[bus] = 0;
    return true;
}

uint32_t arch_spi_set_baudrate(unsigned bus, uint32_t baudrate)
{
    if (bus > 1 || !spi_baud[bus] || !baudrate)
    {
        return 0;
    }

    spi_baud[bus] = baudrate;
    return baudrate;
}

uint32_t arch_spi_get_baudrate(unsigned bus)
{
    return bus < 2 ? spi_baud[bus] : 0;
}

uint32_t arch_i2c_init(unsigned bus, uint32_t baudrate)
{
    return bus < 2 && baudrate == 400000 ? baudrate : 0;
}

static unsigned gpio_irq_closes;
static uint32_t gpio_irq_mask;

bool arch_gpio_irq_open(unsigned pin, uint32_t events)
{
    assert(pin == 29 && events == KERNEL_GPIO_IRQ_RISE);
    gpio_irq_mask = events;
    return true;
}

void arch_gpio_irq_close(unsigned pin, uint32_t events)
{
    assert(pin == 29 && events == KERNEL_GPIO_IRQ_RISE);
    gpio_irq_mask = 0;
    gpio_irq_closes++;
}

int32_t arch_alarm_schedule(uint32_t period, uint32_t token)
{
    alarm_period = period;
    alarm_token = token;
    return 1;
}

void arch_alarm_cancel(int32_t id)
{
    assert(id == 1);
    alarm_cancelled++;
}

uintptr_t arch_syscall(enum kernel_syscall n, uintptr_t a, uintptr_t b, uintptr_t c)
{
    assert(!privileged);
    uintptr_t frame[4] = {n, a, b, c};
    calls++;
    privileged = true;
    kernel_svcall(frame);
    privileged = false;
    return frame[0];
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

int main(void)
{
    assert(!process_create("invalid", NULL, NULL));
    uint32_t parent = process_create_sized("parent", entry, NULL, 256);
    assert(parent && !threads[0].privileged);
    kernel_current[0] = &threads[0];
    threads[0].on_core = true;
    int host_stack;
    void *real_stack = threads[0].stack_limit;
    size_t real_stack_size = threads[0].stack_size;
    threads[0].stack_limit = (void *)(((uintptr_t)&host_stack - 32768) & ~(uintptr_t)31);
    threads[0].stack_size = 65536;

    privileged = false;
    assert(process_current_id() == parent);
    assert(process_exists(parent) && !kernel_is_idle(parent));
    assert(!process_cancelled());
    assert(process_cancel(parent) && process_cancelled());
    assert(process_cancel_requested(parent));
    threads[0].cancel_requested = false;

    uint32_t child = process_create_sized("child", entry, NULL, 256);
    assert(child);
    assert(child != parent);
    assert(!threads[1].privileged);
    process_info_t info[KERNEL_MAX_PROCESS_INFO + 1];
    assert(kernel_process_info(info, KERNEL_MAX_PROCESS_INFO + 1) == 2);
    assert(info[0].id == parent && info[0].process_id == parent && !info[0].parent_id);
    assert(info[1].id == child && info[1].process_id == child && !info[1].parent_id);

    size_t shared_size = 0;
    unsigned before_shared = calls;
    assert(kernel_shared_memory(NULL) && calls == before_shared);
    struct kernel_mutex *mutex = kernel_shared_memory(&shared_size);
    assert(calls == before_shared + 1);
    assert(shared_size == KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE);
    struct shared_region *region = shared_region_claim("lcd", 240, 320);
    assert(region && shared_region_lookup("lcd") == region && !shared_region_lookup("other"));
    assert(shared_region_lock(region));
    *shared_region_pixel(region, 0, 0) = 0x1234;
    struct shared_region_rect rect = {.x = 1, .y = 2, .width = 3, .height = 4};
    unsigned before_dirty = calls;
    assert(shared_region_dirty(region, &rect) && calls == before_dirty);
    assert(shared_region_set_brightness(region, 42) && shared_region_brightness(region) == 42 && calls == before_dirty);
    assert(shared_region_unlock(region));
    assert(shared_region_take_dirty(region, &rect) && rect.x == 0 && rect.y == 0 && calls == before_dirty + 1);
    assert(!shared_region_lock(NULL));
    assert(shared_region_release(region) && !shared_region_lookup("lcd"));
    uint32_t dma = kernel_spi_dma_open(0);
    assert(dma == 1 && dma_open[0]);
    uint16_t dma_buffer[2] = {0x1234, 0xabcd};
    assert(kernel_syscall(KERNEL_SYSCALL_SPI_DMA_WRITE, dma, (uintptr_t)dma_buffer, 2) == 0);
    assert(dma_started[0] && dma_data == dma_buffer && dma_pixels == 2 && threads[0].state == PROCESS_BLOCKED);
    kernel_spi_dma_fired(0);
    assert(threads[0].state == PROCESS_READY);
    assert(kernel_syscall(KERNEL_SYSCALL_SPI_DMA_WRITE, dma, (uintptr_t)dma_buffer, 2) == 1);
    assert(!spi_dma[0].active && kernel_spi_dma_close(dma) && dma_closes == 1);
    struct kernel_semaphore *semaphore = (struct kernel_semaphore *)(mutex + 1);
    kernel_mutex_lock(mutex);
    assert(mutex->owner == &threads[0]);
    kernel_mutex_unlock(mutex);
    assert(mutex->owner == NULL);
    assert(kernel_mutex_lock_cancelable(mutex));
    kernel_mutex_unlock(mutex);

    kernel_semaphore_signal(semaphore);
    assert(kernel_semaphore_try_wait(semaphore));
    assert(!kernel_semaphore_try_wait(semaphore));
    kernel_semaphore_signal(semaphore);
    kernel_semaphore_wait(semaphore);
    kernel_semaphore_signal(semaphore);
    assert(kernel_semaphore_wait_cancelable(semaphore));

    unsigned before = switches;
    mutex->owner = &threads[1];
    assert(kernel_syscall(KERNEL_SYSCALL_MUTEX_LOCK, (uintptr_t)mutex, 0, 0) == 0);
    assert(threads[0].state == PROCESS_BLOCKED && switches == before + 1);
    mutex->owner = NULL;
    assert(kernel_syscall(KERNEL_SYSCALL_MUTEX_LOCK_CANCELABLE, (uintptr_t)mutex, 0, 0) == 1);
    kernel_mutex_unlock(mutex);

    assert(kernel_syscall(KERNEL_SYSCALL_SEMAPHORE_WAIT, (uintptr_t)semaphore, 0, 0) == 0);
    assert(threads[0].state == PROCESS_BLOCKED && switches == before + 2);
    kernel_semaphore_signal(semaphore);
    assert(kernel_syscall(KERNEL_SYSCALL_SEMAPHORE_WAIT_CANCELABLE, (uintptr_t)semaphore, 0, 0) == 1);

    void *allocation = kernel_malloc(32);
    assert(allocation && threads[0].heap_bytes == 32);
    process_set_storage(allocation);
    assert(process_storage() == allocation);
    process_set_storage(NULL);
    assert(process_storage() == NULL);
    kernel_free(allocation);
    assert(threads[0].heap_bytes == 0);

    thread_yield();
    assert(switches == before + 3);
    thread_sleep(10);
    assert(threads[0].state == PROCESS_SLEEPING && switches == before + 4);
    assert(kernel_ticks() == 0 && kernel_started() == false);

    struct kernel_load load;
    kernel_load_info(&load);
    assert(load.ticks == 0);
    struct heap_info heap;
    kernel_heap_info(&heap);
    assert(heap.size == KERNEL_MAX_PROCESSES * KERNEL_ARENA_SIZE);
    struct cpu_info cpu;
    kernel_cpu_info(&cpu);
    assert(strcmp(cpu.chip, "RP2350") == 0);
    kernel_message_text("test", SEVERITY_NORMAL, "from process");
    uint64_t position = 0;
    struct message_info message;
    assert(kernel_message_read(&position, &message) && strcmp(message.text, "from process") == 0);

    char key[] = "svc.key";
    uint8_t data[] = {0x12, 0x34, 0x56, 0x78};
    uint8_t buffer[SHARED_VALUE_HEADER_SIZE + sizeof data] __attribute__((aligned(8)));
    struct shared_memory_value *value = (struct shared_memory_value *)buffer;
    assert(shared_register_result(key, SHARED_TYPE_BYTES, sizeof data) == SHARED_OK);
    assert(shared_publish_result(key, data, sizeof data) == SHARED_OK);
    assert(shared_read_result(key, value, sizeof buffer) == SHARED_OK);
    assert(value->len == sizeof data && memcmp(value->value, data, sizeof data) == 0);
    assert(value->index == 0 && value->count == 1);
    assert(shared_count() == 1);
    struct shared_pool_info shared;
    assert(shared_info_result(&shared) == SHARED_OK && shared.count == 1);
    assert(shared_register("fast", SHARED_TYPE_U16, 0));
    unsigned before_lookup = calls;
    const struct shared_view *fast = shared_lookup("fast");
    assert(fast && calls == before_lookup + 1);
    uint16_t fast_value = 42;
    assert(shared_publish("fast", &fast_value, sizeof fast_value));
    size_t fast_length = 0;
    uint16_t fast_read = 0;
    unsigned before_fast_read = calls;
    assert(shared_view_read(fast, &fast_read, sizeof fast_read, &fast_length));
    assert(fast_read == 42 && fast_length == sizeof fast_read && calls == before_fast_read);
    uint32_t fast_count = 0;
    assert(shared_view_read_count(fast, &fast_read, sizeof fast_read, &fast_length, &fast_count));
    assert(fast_count == 1 && fast_read == 42 && calls == before_fast_read);
    assert(!kernel_bus_lock(KERNEL_BUS_I2C, 2));
    assert(kernel_bus_lock(KERNEL_BUS_I2C, 0));
    assert(!kernel_bus_try_lock(KERNEL_BUS_I2C, 0));
    assert(!kernel_bus_unlock(KERNEL_BUS_I2C, 1));
    kernel_current[0] = &threads[1];
    assert(kernel_bus_lock_impl(KERNEL_BUS_I2C, 0) == 0 && threads[1].state == PROCESS_BLOCKED);
    kernel_current[0] = &threads[0];
    assert(kernel_bus_unlock(KERNEL_BUS_I2C, 0) && threads[1].state == PROCESS_READY);
    kernel_current[0] = &threads[1];
    assert(kernel_bus_lock_impl(KERNEL_BUS_I2C, 0) == 1);
    assert(kernel_bus_unlock(KERNEL_BUS_I2C, 0));
    kernel_current[0] = &threads[0];
    assert(kernel_bus_lock(KERNEL_BUS_PWM, 11) && kernel_bus_unlock(KERNEL_BUS_PWM, 11));
    assert(!kernel_bus_lock(KERNEL_BUS_PWM, 12));
    uint32_t worker_id = thread_spawn("worker", entry, NULL, 256);
    assert(worker_id && worker_id != parent);
    struct thread *worker = &threads[2];
    assert(worker->process_id == parent && worker->parent_id == parent && !worker->process_owner);
    kernel_current[0] = worker;
    struct thread_spawn_args *args = kernel_malloc(sizeof *args);
    assert(args);
    *args = (struct thread_spawn_args){.name = "grandchild", .entry = entry, .stack_size = 256};
    uint32_t grandchild = (uint32_t)arch_syscall(KERNEL_SYSCALL_THREAD_SPAWN, (uintptr_t)args, 0, 0);
    assert(grandchild && grandchild != worker_id);
    kernel_free(args);
    kernel_current[0] = &threads[0];
    assert(threads[3].process_id == parent && threads[3].parent_id == worker_id);
    assert(kernel_process_info(info, KERNEL_MAX_PROCESS_INFO + 1) == 4);
    assert(info[2].id == worker_id && info[2].process_id == parent && info[2].parent_id == parent);
    assert(info[3].id == grandchild && info[3].process_id == parent && info[3].parent_id == worker_id);
    assert(process_cancel(worker_id));

    static const uint16_t instructions[] = {0x0000};
    struct kernel_pio_config *pio_config = kernel_malloc(sizeof *pio_config);
    assert(pio_config);
    *pio_config = (struct kernel_pio_config){.instructions = instructions, .length = 1, .origin = -1,
                                             .set_pin = 4, .in_pin = 5, .push_threshold = 24, .clock_div = 350};
    assert(!kernel_syscall(KERNEL_SYSCALL_PIO_OPEN, (uintptr_t)&pio_value, 0, 0));
    pio_config->instructions = (const uint16_t *)(uintptr_t)0x1234;
    assert(!kernel_syscall(KERNEL_SYSCALL_PIO_OPEN, (uintptr_t)pio_config, 0, 0));
    pio_config->instructions = instructions;
    pio_config->set_pin = pio_config->in_pin;
    assert(!kernel_syscall(KERNEL_SYSCALL_PIO_OPEN, (uintptr_t)pio_config, 0, 0));
    pio_config->set_pin = 4;
    uint32_t pio = kernel_pio_open(pio_config);
    assert(pio == 1 && pio_active);
    uint32_t pio_sample = 0;
    assert(!kernel_pio_read(pio, &pio_sample));
    assert(!kernel_syscall(KERNEL_SYSCALL_PIO_READ, pio, (uintptr_t)&pio_value, 0));
    pio_available = true;
    pio_value = 0x123456;
    assert(kernel_pio_read(pio, &pio_sample) && pio_sample == 0x123456);
    assert(kernel_pio_close(pio) && !pio_active && pio_closes == 1);
    assert(!kernel_pio_read(pio, &pio_sample));
    pio = kernel_pio_open(pio_config);
    assert(pio == 1);
    kernel_free(pio_config);

    assert(!kernel_spi_get_baudrate(0) && !kernel_spi_set_baudrate(0, 1000000));
    assert(!kernel_spi_init(2, 1000000) && !kernel_spi_init(0, 0));
    assert(kernel_spi_init(0, 1000000) == 1000000);
    assert(kernel_spi_get_baudrate(0) == 1000000);
    assert(kernel_spi_set_baudrate(0, 2000000) == 2000000);
    assert(kernel_spi_get_baudrate(0) == 2000000);
    assert(kernel_spi_deinit(0) && !kernel_spi_deinit(0));
    assert(!kernel_spi_get_baudrate(0) && !kernel_spi_set_baudrate(0, 1000000));
    assert(kernel_i2c_init(0, 400000) == 400000 && !kernel_i2c_init(2, 400000));
    assert(kernel_bus_lock(KERNEL_BUS_SPI, 1));
    assert(!kernel_gpio_irq_open(48, KERNEL_GPIO_IRQ_RISE));
    uint32_t irq = kernel_gpio_irq_open(29, KERNEL_GPIO_IRQ_RISE);
    assert(irq == 30 && gpio_irq_mask == KERNEL_GPIO_IRQ_RISE);
    assert(kernel_gpio_irq_open(29, KERNEL_GPIO_IRQ_RISE) == irq);
    assert(kernel_gpio_irq_wait_impl(irq, 1) == 0 && threads[0].state == PROCESS_BLOCKED);
    kernel_gpio_irq_fired(29, KERNEL_GPIO_IRQ_FALL);
    assert(threads[0].state == PROCESS_BLOCKED);
    kernel_gpio_irq_fired(29, KERNEL_GPIO_IRQ_RISE);
    assert(threads[0].state == PROCESS_READY && threads[0].irq_queued);
    assert(kernel_gpio_irq_wait_impl(irq, 1) == 1);
    assert(kernel_gpio_irq_wait_impl(irq, 1) == 0 && threads[0].state == PROCESS_BLOCKED);
    kernel_tick();
    assert(threads[0].state == PROCESS_READY && threads[0].wait_expired);
    assert(kernel_gpio_irq_wait_impl(irq, 1) == 2);
    assert(kernel_gpio_irq_close(irq) && gpio_irq_closes == 1);
    assert(!kernel_gpio_irq_close(irq));
    assert(kernel_gpio_irq_open(29, KERNEL_GPIO_IRQ_RISE) == irq);
    irq_queue_count = 0;
    threads[0].irq_queued = false;

    uint32_t alarm = kernel_alarm_create(250);
    assert(alarm && alarm == alarm_token && alarm_period == 250);
    assert(!kernel_alarm_create(0) && !kernel_alarm_create(60001));
    assert(kernel_alarm_wait_impl(alarm) == 0 && threads[0].state == PROCESS_BLOCKED);
    assert(kernel_alarm_fired(alarm + 1) == 0);
    assert(kernel_alarm_fired(alarm) == -250000);
    assert(threads[0].irq_queued);
    assert(kernel_alarm_wait(alarm));
    assert(kernel_alarm_cancel(alarm) && alarm_cancelled == 1);
    assert(!kernel_alarm_wait(alarm) && kernel_alarm_fired(alarm) == 0);
    alarm = kernel_alarm_create(100);
    assert(alarm);

    assert(kernel_syscall(999, 0, 0, 0) == 0);
    assert(kernel_message_read(&position, &message) && strcmp(message.text, "unknown syscall") == 0);

    assert(kernel_spi_dma_open(1) == 2 && dma_open[1]);
    before = switches;
    assert(kernel_syscall(KERNEL_SYSCALL_EXIT, 0, 0, 0) == 0);
    assert(threads[0].state == PROCESS_UNUSED && switches == before + 1);
    assert(kernel_process_exit_reason(parent) == PROCESS_EXIT_NORMAL);
    assert(!find_alarm(alarm) && alarm_cancelled == 2);
    assert(!pio_active && pio_closes == 2);
    assert(!gpio_irq_mask && gpio_irq_closes == 2);
    assert(!bus_mutex[KERNEL_BUS_SPI][1].owner);
    assert(!dma_open[1] && dma_closes == 2);
    threads[0].state = PROCESS_READY;

    privileged = true;
    threads[0].stack_limit = real_stack;
    threads[0].stack_size = real_stack_size;
    kernel_current[0] = NULL;
    threads[0].on_core = false;
    init_thread(&idle[0], "idle0", idle_stack[0], sizeof idle_stack[0], idle_thread, NULL);
    idle[0].privileged = true;
    assert(kernel_pick_next() == &threads[0] || kernel_current[0] == &threads[1]);
    assert(!selected_privilege);
    kernel_current[0] = NULL;
    threads[0].on_core = false;
    threads[1].on_core = false;
    assert(process_kill(parent) && process_kill(child));
    assert(!process_exists(parent) && !process_exists(child));
    assert(kernel_pick_next() == &idle[0] && selected_privilege);
    assert(process_current_id() == 0);
    assert(calls > 20);
    puts("privilege tests passed");
}
