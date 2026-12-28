// The kernel's message buffer: kernel_message() and kernel_message_read().

#include <assert.h>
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

// The message buffer needs nothing from the CPU but the kernel lock
void *arch_init_stack(void *top, void (*entry)(void *), void *arg)
{
    (void)entry;
    (void)arg;
    return top;
}

bool arch_sp_is_below(const void *sp, const void *limit)
{
    return sp < limit;
}

void arch_pend_switch(void)
{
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
    return 0;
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
    return 0;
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

static bool locked;

uint32_t arch_lock(void)
{
    assert(!locked);
    locked = true;
    return 0;
}

void arch_unlock(uint32_t previous)
{
    (void)previous;
    assert(locked);
    locked = false;
}

uint32_t arch_heap_lock(void)
{
    return 0;
}

void arch_heap_unlock(uint32_t previous)
{
    (void)previous;
}

// Message number n, with text of a length that varies, so that messages do
// not all end up at the same places in the ring.
static void write_numbered(unsigned n)
{
    char text[KERNEL_MESSAGE_TEXT_SIZE];
    snprintf(text, sizeof text, "%u %.*s", n, (int)(n % 60), "............................................................");
    ticks = n;
    kernel_message_text(n % 2 ? "odd" : "even", (enum severity)(n % 4), text);
}

static void check_numbered(const struct message_info *info, unsigned n)
{
    char text[KERNEL_MESSAGE_TEXT_SIZE];
    snprintf(text, sizeof text, "%u %.*s", n, (int)(n % 60), "............................................................");
    assert(info->tick == n && info->severity == (enum severity)(n % 4));
    assert(strcmp(info->category, n % 2 ? "odd" : "even") == 0 && strcmp(info->text, text) == 0);
}

int main(void)
{
    uint64_t position = 0;
    struct message_info info;

    ticks = 123;
    idle[0].cpu_us = 45;
    idle[1].cpu_us = 67;
    struct kernel_load load;
    kernel_load_info(&load);
    assert(load.ticks == 123 && load.idle_us[0] == 45 && load.idle_us[1] == 67);

    uint8_t stack[129];
    memset(stack, STACK_FILL, sizeof stack);
    assert(stack_peak(stack, sizeof stack) == 0);
    stack[128] = 0;
    assert(stack_peak(stack, sizeof stack) == 1);
    stack[64] = 0;
    assert(stack_peak(stack, sizeof stack) == 65);
    stack[3] = 0;
    assert(stack_peak(stack, sizeof stack) == 126);
    stack[0] = 0;
    assert(stack_peak(stack, sizeof stack) == 129);

    // Nothing written yet; the fixed ring is reported separately from heap use
    struct heap_info heap;
    kernel_heap_info(&heap);
    assert(heap.dmesg_bytes == sizeof dmesg_ring_buffer);
    assert(!kernel_message_read(&position, &info));

    // What is written comes back, once, and a later message is found by the
    // same reader
    ticks = 1234;
    kernel_message("heap", SEVERITY_WARNING, "nearly full");
    assert(kernel_message_read(&position, &info));
    assert(info.tick == 1234 && info.severity == SEVERITY_WARNING);
    assert(strcmp(info.category, "heap") == 0 && strcmp(info.text, "nearly full") == 0);
    assert(!kernel_message_read(&position, &info));
    kernel_message("heap", SEVERITY_NORMAL, "better");
    assert(kernel_message_read(&position, &info) && strcmp(info.text, "better") == 0);
    assert(!kernel_message_read(&position, &info));

    // A category or text that is too long is cut short
    char long_text[300];
    memset(long_text, 'x', sizeof long_text - 1);
    long_text[sizeof long_text - 1] = '\0';
    kernel_message_text(long_text, SEVERITY_CRITICAL, long_text);
    assert(kernel_message_read(&position, &info) && info.severity == SEVERITY_CRITICAL);
    assert(strlen(info.category) == KERNEL_MESSAGE_CATEGORY_SIZE - 1 && strlen(info.text) == KERNEL_MESSAGE_TEXT_SIZE - 1);

    // Formatting, literal percent and truncation; the raw API copies any text
    kernel_message("test", SEVERITY_NORMAL, "id %u, %s, 100%%", 42, "ok");
    assert(kernel_message_read(&position, &info));
    assert(strcmp(info.text, "id 42, ok, 100%") == 0);
    kernel_message_text("test", SEVERITY_WARNING, "100% %s");
    assert(kernel_message_read(&position, &info));
    assert(strcmp(info.text, "100% %s") == 0);
    kernel_message("test", SEVERITY_ERROR, "%s", long_text);
    assert(kernel_message_read(&position, &info));
    assert(strlen(info.text) == KERNEL_MESSAGE_TEXT_SIZE - 1 && info.severity == SEVERITY_ERROR);

    // Write several buffers' worth. Whatever the moment, the buffer holds an
    // unbroken run of the most recent messages, each one intact, and a reader
    // that was part-way through carries on from the oldest that is left.
    uint64_t slow_reader = position;
    unsigned slow_next = 0;
    for (unsigned n = 0; n < 20000; n++)
    {
        write_numbered(n);
        assert(dmesg_end - dmesg_start <= DMESG_RING_BUFFER_SIZE);

        if (n % 3000 == 2999)
        {
            assert(kernel_message_read(&slow_reader, &info));
            assert(info.tick >= slow_next && info.tick <= n);
            check_numbered(&info, info.tick);
            slow_next = info.tick + 1;
        }
    }

    assert(dmesg_start > DMESG_RING_BUFFER_SIZE); // the start has moved up, right round the ring

    position = 0;
    assert(kernel_message_read(&position, &info));
    unsigned oldest = info.tick;
    assert(oldest > 0);
    check_numbered(&info, oldest);
    unsigned count = 1;
    while (kernel_message_read(&position, &info))
    {
        check_numbered(&info, oldest + count);
        count++;
    }

    assert(oldest + count == 20000);
    // The buffer is as full as whole messages allow: there was no room to keep one more
    assert(dmesg_end - dmesg_start > DMESG_RING_BUFFER_SIZE - (sizeof(struct message_header) + KERNEL_MESSAGE_CATEGORY_SIZE + KERNEL_MESSAGE_TEXT_SIZE));

    puts("message tests passed");
    return 0;
}
