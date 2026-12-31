#include "hardware/flash.h"
#include "hardware/clocks.h"
#include "pico/stdlib.h"
#include "console.h"
#include "kernel.h"
#include "process.h"
#include "helper.h"
#include "vfs/vfs.h"

#include <string.h>

#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
#ifdef PICO_ON_DEVICE
#include "tusb.h"
#else
void tud_mount_cb(void);
void tud_umount_cb(void);
#endif

void tud_mount_cb(void)
{
    console_usb_event(true);
}

void tud_umount_cb(void)
{
    console_usb_event(false);
}
#endif

#define KERNEL_VERSION 105
#define BOOT_APP_LINE_WIDTH 128
#define BOOT_APP_TEXT_WIDTH (BOOT_APP_LINE_WIDTH - (sizeof("[4294967.295] console: ") - 1))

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
extern const struct process app_cst816d;  // App cst816d.
extern const struct process app_st7789t3;
extern const struct process app_vfshex;
extern const struct process app_testdisk;
extern const struct process app_mount;
extern const struct process app_ls;
extern const struct process app_cd;
extern const struct process app_cat;
extern const struct process app_touch;
extern const struct process app_fdisk;
extern const struct process app_hexdump;
extern const struct process app_mkdir;
extern const struct process app_rm;
extern const struct process app_qmi8658a; // App qmi8658a.
extern const struct process app_mcp3008;

typedef struct
{
    uint8_t manufacturer;
    uint8_t memory_type;
    uint8_t capacity;
    uint8_t reserved;
} flash_info_t;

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
    &app_st7789t3,
    &app_vfshex,
    &app_testdisk,
    &app_mount,
    &app_ls,
    &app_cd,
    &app_cat,
    &app_touch,
    &app_fdisk,
    &app_hexdump,
    &app_mkdir,
    &app_rm,
    &app_qmi8658a,
    &app_mcp3008}; // Processes to register.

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

static flash_info_t get_flash_information(void)
{
    uint8_t tx[4] = {0x9F, 0, 0, 0};
    uint8_t rx[4] = {0};

    flash_do_cmd(tx, rx, sizeof(tx));

    flash_info_t info = {
        .manufacturer = rx[1],
        .memory_type = rx[2],
        .capacity = rx[3],
        .reserved = 0};

    return info;
}

static uint32_t flash_capacity_bytes(uint8_t code)
{
    return code >= 16 && code <= 31 ? 1ul << code : 0;
}

/**
 * @brief Write the boot diagnostics to the kernel message ring.
 * @param cpu Processor information snapshot.
 * @param heap Heap base address or heap snapshot.
 * @param flash Flash memory information.
 * @returns None.
 */
static void boot_messages(const struct cpu_info *cpu, const struct heap_info *heap, const flash_info_t *flash)
{
    const char *reason = get_watchdog_reason(cpu);
    const char usb_stdio[] =
#if defined(LIB_PICO_STDIO_USB) && LIB_PICO_STDIO_USB
        "enabled";
#else
        "disabled";
#endif

    kernel_message("kernel", SEVERITY_NORMAL, "PICO MCU Kernel Version %u.%02u", KERNEL_VERSION / 100, KERNEL_VERSION % 100);
    kernel_message("kernel", SEVERITY_NORMAL, "Credit: Scott Gunn, https://github.com/sjgunn/arm-kernel");
    kernel_message("cpu", SEVERITY_NORMAL, "%s %ux %s @ %lu MHz", cpu->chip, cpu->cores, cpu->core, (unsigned long)(cpu->clock_hz / 1000000));
    kernel_message("cpu", SEVERITY_NORMAL, "System clock:  %lu hz", (unsigned long)clock_get_hz(clk_sys));
    kernel_message("cpu", SEVERITY_NORMAL, "Peripheral clock: %lu hz", (unsigned long)clock_get_hz(clk_peri));
    kernel_message("cpu", SEVERITY_NORMAL, "Serial %s", cpu->serial);
    kernel_message("cpu", SEVERITY_NORMAL, "Board %s; %s; hardware FPU %s", cpu->board, cpu->architecture, cpu->fpu ? "present" : "absent");
    kernel_message("memory", SEVERITY_NORMAL, "SRAM: %lu KiB total (including 8 KiB scratch RAM)", (unsigned long)(cpu->ram_bytes / 1024));
    kernel_message("memory", SEVERITY_NORMAL, "Fixed RAM: %lu bytes; scratch: %lu bytes", (unsigned long)cpu->static_ram_bytes, (unsigned long)cpu->scratch_ram_bytes);
    kernel_message("memory", SEVERITY_NORMAL, "Flash: %lu KiB capacity; firmware %lu bytes", (unsigned long)(cpu->flash_bytes / 1024), (unsigned long)cpu->firmware_bytes);
    kernel_message("memory", SEVERITY_NORMAL, "Arena pool: %lu/%lu bytes allocated; %lu bytes in thread stacks", (unsigned long)heap->arena_bytes, (unsigned long)heap->size, (unsigned long)heap->stacks);
    kernel_message("memory", SEVERITY_NORMAL, "Arena: %lu bytes/process; shared: %lu bytes; %u heap blocks", (unsigned long)heap->arena_size, (unsigned long)heap->shared_size, KERNEL_MAX_HEAP_BLOCKS);
    kernel_message("flash", SEVERITY_NORMAL, "JEDEC raw: %02X %02X %02X %02X", flash->manufacturer, flash->memory_type, flash->capacity, flash->reserved);
    kernel_message("flash", SEVERITY_NORMAL, "Flash manufacturer: %s", flash_manufacturer_name(flash->manufacturer));
    kernel_message("flash", SEVERITY_NORMAL, "Flash type: %s", flash_memory_type_name(flash->manufacturer, flash->memory_type));
    kernel_message("flash", SEVERITY_NORMAL, "Flash size: %lu bytes", (unsigned long)flash_capacity_bytes(flash->capacity));
    kernel_message("scheduler", SEVERITY_NORMAL, "%u process slots; %u bytes default stack; %u ms tick", KERNEL_MAX_PROCESSES, KERNEL_STACK_SIZE, KERNEL_TICK_MS);
    kernel_message("protection", SEVERITY_NORMAL, "MPU: %u regions/core; flash + private stack/heap + fixed shared", cpu->mpu_regions);
    kernel_message("console", SEVERITY_NORMAL, "UART%u: GP%u TX, GP%u RX, %u 8N1; USB stdio %s", PICO_DEFAULT_UART, PICO_DEFAULT_UART_TX_PIN, PICO_DEFAULT_UART_RX_PIN, PICO_DEFAULT_UART_BAUD_RATE, usb_stdio);
    kernel_message("reset", SEVERITY_NORMAL, "Watchdog reason: 0x%02lx (%s)", (unsigned long)cpu->reset_reason, reason);
    kernel_message("reset", SEVERITY_NORMAL, "Scratch[0-3]: %08lx %08lx %08lx %08lx", (unsigned long)cpu->watchdog_scratch[0], (unsigned long)cpu->watchdog_scratch[1], (unsigned long)cpu->watchdog_scratch[2], (unsigned long)cpu->watchdog_scratch[3]);
    kernel_message("reset", SEVERITY_NORMAL, "Scratch[4-7]: %08lx %08lx %08lx %08lx (SDK reserved)", (unsigned long)cpu->watchdog_scratch[4], (unsigned long)cpu->watchdog_scratch[5], (unsigned long)cpu->watchdog_scratch[6], (unsigned long)cpu->watchdog_scratch[7]);

    boot_apps();
}

static void usb_connection_changed(bool connected)
{
    kernel_message("usb", SEVERITY_NORMAL, "USB %s", connected ? "connected" : "disconnected");

    if (connected)
    {
        uint16_t rows, columns;
        for (int i = 0; i < 5; i++)
        {
            if (console_terminal_size(50, &rows, &columns))
            {
                kernel_message("console", SEVERITY_NORMAL, "Terminal Detected: %u rows x %u columns", (unsigned)rows, (unsigned)columns);
                break;
            }
        }

        console_printf("\r\nConsole Ready\n> ");
    }
}

/**
 * @brief Initialize the board, create the trusted console service, and start the scheduler.
 * @returns Never returns while the scheduler is running.
 */
int main(void)
{
    struct cpu_info cpu;
    kernel_cpu_info(&cpu); // capture the reset and watchdog scratch registers before stdio starts

    console_set_usb_callback(usb_connection_changed);

    stdio_init_all();

    if (!process_register(processes, sizeof processes / sizeof processes[0]))
    {
        panic("could not register processes");
    }

    if (!kernel_service_create("console", console_thread, NULL, 2048))
    {
        panic("could not create console service");
    }

    if (!kernel_service_create("vfs", vfs_thread, NULL, 6144))
    {
        panic("could not create vfs service");
    }

    struct heap_info heap;
    kernel_heap_info(&heap);

    flash_info_t flash_info = get_flash_information();
    boot_messages(&cpu, &heap, &flash_info);

    uint16_t kernel_version = KERNEL_VERSION;
    shared_register_result("kernel:version", SHARED_TYPE_U16, 0);
    shared_publish_result("kernel:version", &kernel_version, sizeof kernel_version);

    shared_register_result("cpu:chip", SHARED_TYPE_STRING, strlen(cpu.chip));
    shared_publish_result("cpu:chip", cpu.chip, strlen(cpu.chip));

    shared_register_result("cpu:cores", SHARED_TYPE_U32, 0);
    shared_publish_result("cpu:cores", &cpu.cores, sizeof cpu.cores);

    shared_register_result("cpu:core", SHARED_TYPE_STRING, strlen(cpu.core));
    shared_publish_result("cpu:core", cpu.core, strlen(cpu.core));

    uint32_t system_clock = clock_get_hz(clk_sys);
    shared_register_result("cpu:system_clock", SHARED_TYPE_U32, 0);
    shared_publish_result("cpu:system_clock", &system_clock, sizeof system_clock);

    uint32_t peripheral_clock = clock_get_hz(clk_peri);
    shared_register_result("cpu:peripheral_clock", SHARED_TYPE_U32, 0);
    shared_publish_result("cpu:peripheral_clock", &peripheral_clock, sizeof peripheral_clock);

    shared_register_result("cpu:serial", SHARED_TYPE_STRING, strlen(cpu.serial));
    shared_publish_result("cpu:serial", cpu.serial, strlen(cpu.serial));

    shared_register_result("cpu:sram", SHARED_TYPE_U32, 0);
    shared_publish_result("cpu:sram", &cpu.ram_bytes, sizeof cpu.ram_bytes);

    shared_register_result("flash:manufacturer", SHARED_TYPE_STRING, strlen(flash_manufacturer_name(flash_info.manufacturer)));
    shared_publish_result("flash:manufacturer", flash_manufacturer_name(flash_info.manufacturer), strlen(flash_manufacturer_name(flash_info.manufacturer)));

    shared_register_result("flash:type", SHARED_TYPE_STRING, strlen(flash_memory_type_name(flash_info.manufacturer, flash_info.memory_type)));
    shared_publish_result("flash:type", flash_memory_type_name(flash_info.manufacturer, flash_info.memory_type), strlen(flash_memory_type_name(flash_info.manufacturer, flash_info.memory_type)));

    uint32_t flash_capacity = flash_capacity_bytes(flash_info.capacity);
    shared_register_result("flash:capacity", SHARED_TYPE_U32, 0);
    shared_publish_result("flash:capacity", &flash_capacity, sizeof flash_capacity);

    kernel_start();
}
