#include "pico/stdlib.h"
#include "apps/apps.h"
#include "kernel.h"

static void boot_messages(const struct cpu_info *cpu, const struct heap_info *heap)
{
    kernel_message("kernel", SEVERITY_NORMAL, "MTech MCU Kernel Version 1.00");
    kernel_message("cpu", SEVERITY_NORMAL, "%s %ux %s @ %lu MHz", cpu->chip, cpu->cores, cpu->core, (unsigned long)(cpu->clock_hz / 1000000));
    kernel_message("cpu", SEVERITY_NORMAL, "Serial %s", cpu->serial);
    kernel_message("cpu", SEVERITY_NORMAL, "board %s; %s; hardware FPU %s", cpu->board, cpu->architecture, cpu->fpu ? "present" : "absent");
    kernel_message("memory", SEVERITY_NORMAL, "SRAM: %lu KiB total (including 8 KiB scratch RAM)", (unsigned long)(cpu->ram_bytes / 1024));
    kernel_message("memory", SEVERITY_NORMAL, "flash: %lu KiB capacity; firmware %lu bytes", (unsigned long)(cpu->flash_bytes / 1024), (unsigned long)cpu->firmware_bytes);
    kernel_message("memory", SEVERITY_NORMAL, "heap: %lu bytes total; %lu bytes reserved for thread stacks", (unsigned long)heap->size, (unsigned long)heap->stacks);
    kernel_message("scheduler", SEVERITY_NORMAL, "%u thread slots; %u bytes default stack; %u ms tick", KERNEL_MAX_THREADS, KERNEL_STACK_SIZE, KERNEL_TICK_MS);
    kernel_message("console", SEVERITY_NORMAL, "UART%u: GP%u TX, GP%u RX, %u 8N1; USB stdio %s", PICO_DEFAULT_UART, PICO_DEFAULT_UART_TX_PIN, PICO_DEFAULT_UART_RX_PIN, PICO_DEFAULT_UART_BAUD_RATE,
#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
                   "enabled");
#else
                   "disabled");
#endif

    const char *reason = "other";
    switch (cpu->reset_reason)
    {
    case 0:
        reason = "none";
        break;

    case 1:
        reason = "timer";
        break;

    case 2:
        reason = "force";
        break;

    case 3:
        reason = "timer+force";
        break;
    }

    kernel_message("reset", SEVERITY_NORMAL, "watchdog reason: 0x%02lx (%s)", (unsigned long)cpu->reset_reason, reason);
    kernel_message("reset", SEVERITY_NORMAL, "scratch[0-3]: %08lx %08lx %08lx %08lx", (unsigned long)cpu->watchdog_scratch[0], (unsigned long)cpu->watchdog_scratch[1], (unsigned long)cpu->watchdog_scratch[2], (unsigned long)cpu->watchdog_scratch[3]);
    kernel_message("reset", SEVERITY_NORMAL, "scratch[4-7]: %08lx %08lx %08lx %08lx (SDK reserved)", (unsigned long)cpu->watchdog_scratch[4], (unsigned long)cpu->watchdog_scratch[5], (unsigned long)cpu->watchdog_scratch[6], (unsigned long)cpu->watchdog_scratch[7]);
}

int main(void)
{
    struct cpu_info cpu;
    kernel_cpu_info(&cpu); // capture the reset and watchdog scratch registers before stdio starts
    stdio_init_all();

    if (!thread_create_sized("console", console_thread, NULL, 1024))
    {
        panic("could not create thread 'console'");
    }

    struct heap_info heap;
    kernel_heap_info(&heap);
    boot_messages(&cpu, &heap);

    char blink_name[] = "blink";
    char *blink_args[] = {blink_name};
    if (!apps_launch(blink_name, 1, blink_args, false, false))
    {
        panic("could not start app 'blink'");
    }

    kernel_start();
}
