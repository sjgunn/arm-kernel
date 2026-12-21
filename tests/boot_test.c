#include <assert.h>
#include <stdarg.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "pico.h"
#define PICO_DEFAULT_UART 0
#define PICO_DEFAULT_UART_TX_PIN 0
#define PICO_DEFAULT_UART_RX_PIN 1
#ifndef PICO_DEFAULT_UART_BAUD_RATE
#define PICO_DEFAULT_UART_BAUD_RATE 115200
#endif
#define main firmware_main
#include "../src/main.c"
#undef main

static unsigned count;
static struct message_info messages[20];
static jmp_buf boot;
static bool console_created;
static bool blink_started;
static struct thread console_thread_stub;

void kernel_message(const char *category, enum severity severity, const char *format, ...)
{
    assert(count < sizeof messages / sizeof messages[0]);
    assert(strlen(category) < sizeof messages[count].category);
    assert(severity == SEVERITY_NORMAL);
    snprintf(messages[count].category, sizeof messages[count].category, "%s", category);
    va_list args;
    va_start(args, format);
    int n = vsnprintf(messages[count].text, sizeof messages[count].text, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof messages[count].text);
    count++;
}

void stdio_init_all(void) {}
void console_thread(void *arg) { (void)arg; }

void kernel_cpu_info(struct cpu_info *info)
{
    *info = (struct cpu_info){.chip = "RP2040", .core = "Cortex-M0+", .board = "pico",
                              .serial = "E660123456789ABC", .architecture = "ARMv6-M",
                              .clock_hz = 400000000, .cores = 2};
}

void kernel_heap_info(struct heap_info *info) { *info = (struct heap_info){0}; }

struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t size)
{
    assert(strcmp(name, "console") == 0 && entry == console_thread && !arg && size == 5120);
    console_created = true;
    return &console_thread_stub;
}

uint32_t apps_launch(const char *name, int argc, char **argv, bool foreground, bool from_console)
{
    assert(console_created && strcmp(name, "blink") == 0 && argc == 1);
    assert(argv && strcmp(argv[0], "blink") == 0 && !foreground && !from_console);
    blink_started = true;
    return 1;
}

void kernel_start(void)
{
    assert(console_created && blink_started);
    longjmp(boot, 1);
}

static const char *text(const char *category, unsigned n)
{
    for (unsigned i = 0; i < count; i++)
    {
        if (strcmp(messages[i].category, category) == 0 && n-- == 0)
            return messages[i].text;
    }
    assert(0 && "missing message");
    return NULL;
}

int main(void)
{
    struct cpu_info cpu = {
        .chip = "RP2040", .core = "Cortex-M0+", .board = "pico", .serial = "E660123456789ABC",
        .architecture = "ARMv6-M", .clock_hz = 400000000, .cores = 2,
        .ram_bytes = 264 * 1024, .flash_bytes = 2 * 1024 * 1024, .firmware_bytes = 58000,
        .reset_reason = 0, .watchdog_scratch = {0x01234567, 0x89abcdef, 0xffffffff, 0, 1, 2, 3, 4},
    };
    struct heap_info heap = {.size = 210000, .stacks = 2048};
    boot_messages(&cpu, &heap);
    assert(count == 12);
    assert(strcmp(text("kernel", 0), "MTech MCU Kernel Version 1.00") == 0);
    assert(strcmp(text("kernel", 1), "RP2040 2x Cortex-M0+ @ 400 MHz") == 0);
    assert(strcmp(text("kernel", 2), "Serial E660123456789ABC") == 0);
    assert(strcmp(text("cpu", 0), "board pico; ARMv6-M; hardware FPU absent") == 0);
    assert(strcmp(text("memory", 0), "SRAM: 264 KiB total (including 8 KiB scratch RAM)") == 0);
    assert(strcmp(text("memory", 1), "flash: 2048 KiB capacity; firmware 58000 bytes") == 0);
    assert(strcmp(text("memory", 2), "heap: 210000 bytes total; 2048 bytes reserved for thread stacks") == 0);
    assert(strcmp(text("scheduler", 0), "32 thread slots; 2048 bytes default stack; 1 ms tick") == 0);
#if PICO_DEFAULT_UART_BAUD_RATE == 1000000
#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
    assert(strcmp(text("console", 0), "UART0: GP0 TX, GP1 RX, 1000000 8N1; USB stdio enabled") == 0);
#else
    assert(strcmp(text("console", 0), "UART0: GP0 TX, GP1 RX, 1000000 8N1; USB stdio disabled") == 0);
#endif
#else
#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
    assert(strcmp(text("console", 0), "UART0: GP0 TX, GP1 RX, 115200 8N1; USB stdio enabled") == 0);
#else
    assert(strcmp(text("console", 0), "UART0: GP0 TX, GP1 RX, 115200 8N1; USB stdio disabled") == 0);
#endif
#endif
    assert(strcmp(text("reset", 0), "watchdog reason: 0x00 (none)") == 0);
    assert(strcmp(text("reset", 1), "scratch[0-3]: 01234567 89abcdef ffffffff 00000000") == 0);
    assert(strcmp(text("reset", 2), "scratch[4-7]: 00000001 00000002 00000003 00000004 (SDK reserved)") == 0);

    cpu.chip = "RP2350"; cpu.core = "Cortex-M33"; cpu.board = "pico2";
    cpu.architecture = "ARMv8-M Mainline"; cpu.fpu = true; cpu.clock_hz = 150000000;
    cpu.ram_bytes = 520 * 1024; cpu.flash_bytes = 4 * 1024 * 1024; cpu.firmware_bytes = 39000;
    count = 0;
    cpu.reset_reason = 1;
    boot_messages(&cpu, &heap);
    assert(strcmp(text("cpu", 0), "board pico2; ARMv8-M Mainline; hardware FPU present") == 0);
    assert(strcmp(text("memory", 0), "SRAM: 520 KiB total (including 8 KiB scratch RAM)") == 0);
    assert(strcmp(text("memory", 1), "flash: 4096 KiB capacity; firmware 39000 bytes") == 0);
    assert(strcmp(text("reset", 0), "watchdog reason: 0x01 (timer)") == 0);
    count = 0;
    cpu.reset_reason = 2;
    boot_messages(&cpu, &heap);
    assert(strcmp(text("reset", 0), "watchdog reason: 0x02 (force)") == 0);
    count = 0;
    cpu.reset_reason = 3;
    boot_messages(&cpu, &heap);
    assert(strcmp(text("reset", 0), "watchdog reason: 0x03 (timer+force)") == 0);

    count = 0;
    if (setjmp(boot) == 0)
        firmware_main();
    assert(console_created && blink_started);

    puts("boot tests passed");
    return 0;
}
