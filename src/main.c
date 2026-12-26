#include "pico/stdlib.h"
#include "console.h"
#include "kernel.h"
#include "process.h"

#include <string.h>

#define BOOT_APP_LINE_WIDTH 128                                                             // Boot app line width.
#define BOOT_APP_TEXT_WIDTH (BOOT_APP_LINE_WIDTH - (sizeof("[4294967.295] console: ") - 1)) // Boot app text width.

extern const struct process app_attach;   // App attach.
extern const struct process app_dmesg;    // App dmesg.
extern const struct process app_help;     // App help.
extern const struct process app_kill;     // App kill.
extern const struct process app_reboot;   // App reboot.
extern const struct process app_run;      // App run.
extern const struct process app_shared;   // App shared.
extern const struct process app_startup;  // App startup.
extern const struct process app_top;      // App top.
extern const struct process app_usbboot;  // App usbboot.
extern const struct process app_watch;    // App watch.
extern const struct process app_test;     // App test.
extern const struct process app_thread;   // App thread.
extern const struct process app_counter;  // App counter.
extern const struct process app_blink;    // App blink.
extern const struct process app_hx711;    // App hx711.
extern const struct process app_max31865; // App max31865.
extern const struct process app_cst816d; // App cst816d.

static const struct process *const processes[] = {
    &app_attach,
    &app_dmesg,
    &app_help,
    &app_kill,
    &app_reboot,
    &app_run,
    &app_shared,
    &app_startup,
    &app_top,
    &app_usbboot,
    &app_watch,
    &app_test,
    &app_thread,
    &app_counter,
    &app_blink,
    &app_hx711,
    &app_max31865,
    &app_cst816d,
}; // Processes to register.

/**
 * @brief Translate the watchdog reset reason into a readable label.
 * @param cpu Processor information snapshot.
 * @returns Result of the operation.
 */
static const char *get_watchdog_reason(const struct cpu_info *cpu)
{
    switch (cpu->reset_reason)
    {
    default:
        return "other";

    case 0:
        return "none";

    case 1:
        return "timer";

    case 2:
        return "force";

    case 3:
        return "timer+force";
    }
}

/**
 * @brief Log registered application names in display order without exceeding the terminal width.
 * @returns None.
 */
static void boot_apps(void)
{
    static const char prefix[] = "Applications; ";
    char line[BOOT_APP_TEXT_WIDTH + 1];
    size_t used = sizeof prefix - 1;
    memcpy(line, prefix, used);
    bool names = false;
    for (unsigned i = 0;; i++)
    {
        const char *name = process_name_at(i);
        if (!name)
        {
            break;
        }

        size_t length = strlen(name);
        if (!length)
        {
            continue;
        }

        if (names && used + 2 + length >= sizeof line)
        {
            line[used] = '\0';
            kernel_message("console", SEVERITY_NORMAL, "%s", line);
            used = sizeof prefix - 1;
            names = false;
        }

        if (names)
        {
            memcpy(line + used, ", ", 2);
            used += 2;
        }

        if (length >= sizeof line - used)
        {
            length = sizeof line - used - 1;
        }

        memcpy(line + used, name, length);
        used += length;
        names = length != 0;
    }

    if (!names)
    {
        memcpy(line + used, "no apps", sizeof "no apps");
    }

    else
    {
        line[used] = '\0';
    }

    kernel_message("console", SEVERITY_NORMAL, "%s", line);
}

/**
 * @brief Write the boot diagnostics to the kernel message ring.
 * @param cpu Processor information snapshot.
 * @param heap Heap base address or heap snapshot.
 * @returns None.
 */
static void boot_messages(const struct cpu_info *cpu, const struct heap_info *heap)
{
    const char *reason = get_watchdog_reason(cpu);
    const char usb_stdio[] =
#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
        "enabled";
#else
        "disabled";
#endif

    kernel_message("kernel", SEVERITY_NORMAL, "PICO MCU Kernel Version 1.03");
    kernel_message("kernel", SEVERITY_NORMAL, "Credit: Scott Gunn, https://github.com/sjgunn/arm-kernel");
    kernel_message("cpu", SEVERITY_NORMAL, "%s %ux %s @ %lu MHz", cpu->chip, cpu->cores, cpu->core, (unsigned long)(cpu->clock_hz / 1000000));
    kernel_message("cpu", SEVERITY_NORMAL, "Serial %s", cpu->serial);
    kernel_message("cpu", SEVERITY_NORMAL, "Board %s; %s; hardware FPU %s", cpu->board, cpu->architecture, cpu->fpu ? "present" : "absent");
    kernel_message("memory", SEVERITY_NORMAL, "SRAM: %lu KiB total (including 8 KiB scratch RAM)", (unsigned long)(cpu->ram_bytes / 1024));
    kernel_message("memory", SEVERITY_NORMAL, "Fixed RAM: %lu bytes; scratch: %lu bytes", (unsigned long)cpu->static_ram_bytes, (unsigned long)cpu->scratch_ram_bytes);
    kernel_message("memory", SEVERITY_NORMAL, "Flash: %lu KiB capacity; firmware %lu bytes", (unsigned long)(cpu->flash_bytes / 1024), (unsigned long)cpu->firmware_bytes);
    kernel_message("memory", SEVERITY_NORMAL, "Arena pool: %lu/%lu bytes allocated; %lu bytes in thread stacks", (unsigned long)heap->arena_bytes, (unsigned long)heap->size, (unsigned long)heap->stacks);
    kernel_message("memory", SEVERITY_NORMAL, "Arena: %lu bytes/process; shared: %lu bytes; %u heap blocks", (unsigned long)heap->arena_size, (unsigned long)heap->shared_size, KERNEL_MAX_HEAP_BLOCKS);
    kernel_message("scheduler", SEVERITY_NORMAL, "%u process slots; %u bytes default stack; %u ms tick", KERNEL_MAX_PROCESSES, KERNEL_STACK_SIZE, KERNEL_TICK_MS);
    kernel_message("protection", SEVERITY_NORMAL, "MPU: %u regions/core; flash + private stack/heap + fixed shared", cpu->mpu_regions);
    kernel_message("console", SEVERITY_NORMAL, "UART%u: GP%u TX, GP%u RX, %u 8N1; USB stdio %s", PICO_DEFAULT_UART, PICO_DEFAULT_UART_TX_PIN, PICO_DEFAULT_UART_RX_PIN, PICO_DEFAULT_UART_BAUD_RATE, usb_stdio);
    kernel_message("reset", SEVERITY_NORMAL, "Watchdog reason: 0x%02lx (%s)", (unsigned long)cpu->reset_reason, reason);
    kernel_message("reset", SEVERITY_NORMAL, "Scratch[0-3]: %08lx %08lx %08lx %08lx", (unsigned long)cpu->watchdog_scratch[0], (unsigned long)cpu->watchdog_scratch[1], (unsigned long)cpu->watchdog_scratch[2], (unsigned long)cpu->watchdog_scratch[3]);
    kernel_message("reset", SEVERITY_NORMAL, "Scratch[4-7]: %08lx %08lx %08lx %08lx (SDK reserved)", (unsigned long)cpu->watchdog_scratch[4], (unsigned long)cpu->watchdog_scratch[5], (unsigned long)cpu->watchdog_scratch[6], (unsigned long)cpu->watchdog_scratch[7]);

    boot_apps();
}

/**
 * @brief Initialize the board, create the trusted console service, and start the scheduler.
 * @returns Never returns while the scheduler is running.
 */
int main(void)
{
    struct cpu_info cpu;
    kernel_cpu_info(&cpu); // capture the reset and watchdog scratch registers before stdio starts
    stdio_init_all();

    if (!process_register(processes, sizeof processes / sizeof processes[0]))
    {
        panic("could not register processes");
    }

    if (!kernel_service_create("console", console_thread, NULL, 2048))
    {
        panic("could not create console service");
    }

    struct heap_info heap;
    kernel_heap_info(&heap);
    boot_messages(&cpu, &heap);
    kernel_start();
}
