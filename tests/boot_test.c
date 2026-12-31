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
static struct message_info messages[24];
static jmp_buf boot;
static bool stdio_started;
static bool heap_checked;
static bool console_created;
static bool vfs_created;
static bool registered;
static const char *names[16] = {"alpha", "beta", NULL};

void flash_do_cmd(const uint8_t *tx, uint8_t *rx, size_t length)
{
    assert(length == 4 && tx[0] == 0x9f);
    rx[1] = 0xef;
    rx[2] = 0x40;
    rx[3] = 0x18;
}

uint32_t clock_get_hz(clock_handle_t clock)
{
    return clock == clk_sys ? 350000000 : 175000000;
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    if (strcmp(key, "cpu:chip") == 0 || strcmp(key, "cpu:core") == 0 || strcmp(key, "cpu:serial") == 0 ||
        strcmp(key, "flash:manufacturer") == 0 || strcmp(key, "flash:type") == 0)
    {
        assert(type == SHARED_TYPE_STRING && max_len > 0);
    }

    else
    {
        assert((strcmp(key, "kernel:version") == 0 && type == SHARED_TYPE_U16) ||
               ((strcmp(key, "cpu:cores") == 0 || strcmp(key, "cpu:system_clock") == 0 ||
                 strcmp(key, "cpu:peripheral_clock") == 0 || strcmp(key, "cpu:sram") == 0 ||
                 strcmp(key, "flash:capacity") == 0) && type == SHARED_TYPE_U32));
        assert(max_len == 0);
    }

    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    if (strcmp(key, "cpu:chip") == 0)
    {
        assert(len == strlen("RP2350") && memcmp(value, "RP2350", len) == 0);
    }

    else
    {
        assert(value && len > 0);
    }

    return SHARED_OK;
}

static int app_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

#define TEST_APP(command) const struct process app_##command = {.name = #command, .entry = app_entry}
TEST_APP(attach);
TEST_APP(counter);
TEST_APP(dmesg);
TEST_APP(help);
TEST_APP(kill);
TEST_APP(reboot);
TEST_APP(run);
TEST_APP(shared);
TEST_APP(startup);
TEST_APP(test);
TEST_APP(thread);
TEST_APP(top);
TEST_APP(usbboot);
TEST_APP(watch);
TEST_APP(blink);
TEST_APP(hx711);
TEST_APP(max31865);
TEST_APP(cst816d);
TEST_APP(st7789t3);
TEST_APP(vfshex);
TEST_APP(testdisk);
TEST_APP(mount);
TEST_APP(ls);
TEST_APP(cd);
TEST_APP(cat);
TEST_APP(touch);
TEST_APP(fdisk);
TEST_APP(hexdump);
TEST_APP(mkdir);
TEST_APP(rm);
TEST_APP(qmi8658a);
TEST_APP(mcp3008);
#undef TEST_APP

bool process_register(const struct process *const *apps, size_t count)
{
    assert(stdio_started && !registered && !console_created);
    assert(count == 32 && strcmp(apps[0]->name, "attach") == 0 && strcmp(apps[14]->name, "blink") == 0 &&
           strcmp(apps[15]->name, "hx711") == 0 && strcmp(apps[16]->name, "max31865") == 0 &&
           strcmp(apps[17]->name, "cst816d") == 0 && strcmp(apps[18]->name, "st7789t3") == 0 &&
           strcmp(apps[31]->name, "mcp3008") == 0);
    registered = true;
    return true;
}

const char *process_name_at(unsigned index)
{
    return index < sizeof names / sizeof names[0] ? names[index] : NULL;
}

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

void stdio_init_all(void)
{
    assert(!stdio_started);
    stdio_started = true;
}

void sleep_ms(uint32_t ms)
{
    (void)ms;
}

void stdio_flush(void)
{
    assert(stdio_started);
}

void console_thread(void *arg)
{
    (void)arg;
}

void vfs_thread(void *arg)
{
    (void)arg;
}

void console_set_usb_callback(void (*callback)(bool connected))
{
    assert(callback);
}

bool console_terminal_size(uint32_t timeout_ms, uint16_t *rows, uint16_t *columns)
{
    (void)timeout_ms;
    (void)rows;
    (void)columns;
    return false;
}

void console_printf(const char *format, ...)
{
    (void)format;
}

void kernel_cpu_info(struct cpu_info *info)
{
    assert(!stdio_started);
    *info = (struct cpu_info){.chip = "RP2350", .core = "Cortex-M33", .board = "pico2", .serial = "E660123456789ABC", .architecture = "ARMv8-M Mainline", .clock_hz = 350000000, .cores = 2, .fpu = true, .mpu_regions = 8};
}

void kernel_heap_info(struct heap_info *info)
{
    assert(stdio_started);
    heap_checked = true;
    *info = (struct heap_info){0};
}

uint32_t kernel_service_create(const char *name, process_entry_t entry, void *arg, size_t size)
{
    if (strcmp(name, "console") == 0)
    {
        assert(entry == console_thread && !arg && size == 2048);
        console_created = true;
    }

    else
    {
        assert(strcmp(name, "vfs") == 0 && entry == vfs_thread && !arg && size == 6144);
        vfs_created = true;
    }

    return 1;
}

void kernel_start(void)
{
    assert(stdio_started && registered && heap_checked && console_created && vfs_created && count == 23);
    longjmp(boot, 1);
}

static const char *text(const char *category, unsigned n)
{
    for (unsigned i = 0; i < count; i++)
    {
        if (strcmp(messages[i].category, category) == 0 && n-- == 0)
        {
            return messages[i].text;
        }
    }

    assert(0 && "missing message");
    return NULL;
}

int main(void)
{
    struct cpu_info cpu = {
        .chip = "RP2350",
        .core = "Cortex-M33",
        .board = "pico2",
        .serial = "E660123456789ABC",
        .architecture = "ARMv8-M Mainline",
        .clock_hz = 350000000,
        .cores = 2,
        .fpu = true,
        .mpu_regions = 8,
        .ram_bytes = 520 * 1024,
        .static_ram_bytes = 320000,
        .scratch_ram_bytes = 8192,
        .flash_bytes = 4 * 1024 * 1024,
        .firmware_bytes = 58000,
        .reset_reason = 0,
        .watchdog_scratch = {0x01234567, 0x89abcdef, 0xffffffff, 0, 1, 2, 3, 4},
    };

    struct heap_info heap = {.size = 262144, .stacks = 2048, .arena_size = 8192, .arena_bytes = 8192, .shared_size = 4096};
    flash_info_t flash = {.manufacturer = 0xef, .memory_type = 0x40, .capacity = 0x18};
    boot_messages(&cpu, &heap, &flash);
    assert(count == 23);
    assert(strcmp(text("kernel", 0), "PICO MCU Kernel Version 1.05") == 0);
    assert(strcmp(text("kernel", 1), "Credit: Scott Gunn, https://github.com/sjgunn/arm-kernel") == 0);
    assert(strcmp(text("cpu", 0), "RP2350 2x Cortex-M33 @ 350 MHz") == 0);
    assert(strcmp(text("cpu", 1), "System clock:  350000000 hz") == 0);
    assert(strcmp(text("cpu", 2), "Peripheral clock: 175000000 hz") == 0);
    assert(strcmp(text("cpu", 3), "Serial E660123456789ABC") == 0);
    assert(strcmp(text("cpu", 4), "Board pico2; ARMv8-M Mainline; hardware FPU present") == 0);
    assert(strcmp(text("memory", 0), "SRAM: 520 KiB total (including 8 KiB scratch RAM)") == 0);
    assert(strcmp(text("memory", 1), "Fixed RAM: 320000 bytes; scratch: 8192 bytes") == 0);
    assert(strcmp(text("memory", 2), "Flash: 4096 KiB capacity; firmware 58000 bytes") == 0);
    assert(strcmp(text("memory", 3), "Arena pool: 8192/262144 bytes allocated; 2048 bytes in thread stacks") == 0);
    assert(strcmp(text("memory", 4), "Arena: 8192 bytes/process; shared: 4096 bytes; 256 heap blocks") == 0);
    assert(strcmp(text("flash", 0), "JEDEC raw: EF 40 18 00") == 0);
    assert(strcmp(text("flash", 1), "Flash manufacturer: Winbond") == 0);
    assert(strcmp(text("flash", 2), "Flash type: W25Q") == 0);
    assert(strcmp(text("flash", 3), "Flash size: 16777216 bytes") == 0);
    assert(strcmp(text("scheduler", 0), "32 process slots; 2048 bytes default stack; 1 ms tick") == 0);
    assert(strcmp(text("protection", 0), "MPU: 8 regions/core; flash + private stack/heap + fixed shared") == 0);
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
    assert(strcmp(text("console", 1), "Applications; alpha, beta") == 0);
    assert(strcmp(text("reset", 0), "Watchdog reason: 0x00 (none)") == 0);
    assert(strcmp(text("reset", 1), "Scratch[0-3]: 01234567 89abcdef ffffffff 00000000") == 0);
    assert(strcmp(text("reset", 2), "Scratch[4-7]: 00000001 00000002 00000003 00000004 (SDK reserved)") == 0);

    flash.capacity = 32;
    count = 0;
    boot_messages(&cpu, &heap, &flash);
    assert(strcmp(text("flash", 3), "Flash size: 0 bytes") == 0);
    flash.capacity = 0x18;

    cpu.chip = "RP2350";
    cpu.core = "Cortex-M33";
    cpu.board = "pico2";
    cpu.architecture = "ARMv8-M Mainline";
    cpu.fpu = true;
    cpu.clock_hz = 150000000;
    cpu.ram_bytes = 520 * 1024;
    cpu.flash_bytes = 4 * 1024 * 1024;
    cpu.firmware_bytes = 39000;
    count = 0;
    cpu.reset_reason = 1;
    boot_messages(&cpu, &heap, &flash);
    assert(strcmp(text("cpu", 4), "Board pico2; ARMv8-M Mainline; hardware FPU present") == 0);
    assert(strcmp(text("memory", 0), "SRAM: 520 KiB total (including 8 KiB scratch RAM)") == 0);
    assert(strcmp(text("memory", 2), "Flash: 4096 KiB capacity; firmware 39000 bytes") == 0);
    assert(strcmp(text("reset", 0), "Watchdog reason: 0x01 (timer)") == 0);
    count = 0;
    cpu.reset_reason = 2;
    boot_messages(&cpu, &heap, &flash);
    assert(strcmp(text("reset", 0), "Watchdog reason: 0x02 (force)") == 0);
    count = 0;
    cpu.reset_reason = 3;
    boot_messages(&cpu, &heap, &flash);
    assert(strcmp(text("reset", 0), "Watchdog reason: 0x03 (timer+force)") == 0);

    count = 0;
    stdio_started = false;
    heap_checked = false;
    console_created = false;
    registered = false;
    if (setjmp(boot) == 0)
    {
        firmware_main();
    }

    assert(stdio_started && registered && heap_checked && console_created && count == 23);

    static const char *long_names[] = {
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", "cccccccccccccccccccccccccccccc",
        "dddddddddddddddddddddddddddddd", "eeeeeeeeeeeeeeeeeeeeeeeeeeeeee", NULL,
    };
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
    {
        names[i] = NULL;
    }

    count = 0;
    boot_apps();
    assert(count == 1 && strcmp(text("console", 0), "Applications; no apps") == 0);

    for (unsigned i = 0; i < sizeof long_names / sizeof long_names[0] && i < sizeof names / sizeof names[0]; i++)
    {
        names[i] = long_names[i];
    }

    count = 0;
    boot_apps();
    assert(count == 3);
    assert(strstr(text("console", 0), long_names[0]) && strstr(text("console", 0), long_names[1]));
    assert(strstr(text("console", 1), long_names[2]) && strstr(text("console", 1), long_names[3]));
    assert(strstr(text("console", 2), long_names[4]));
    for (unsigned i = 0; i < count; i++)
    {
        assert(strlen("[4294967.295] console: ") + strlen(text("console", i)) <= BOOT_APP_LINE_WIDTH);
    }

    static const char *current_names[] = {
        "attach", "counter", "dmesg", "help", "kill", "reboot", "run", "shared",
        "startup", "test", "thread", "top", "usbboot", "watch", NULL,
    };
    for (unsigned i = 0; i < sizeof current_names / sizeof current_names[0]; i++)
    {
        names[i] = current_names[i];
    }

    count = 0;
    boot_apps();
    assert(count == 2);
    assert(strcmp(text("console", 0), "Applications; attach, counter, dmesg, help, kill, reboot, run, shared, startup, test, thread, top") == 0);
    assert(strcmp(text("console", 1), "Applications; usbboot, watch") == 0);
    assert(strlen("[4294967.295] console: ") + strlen(text("console", 0)) <= BOOT_APP_LINE_WIDTH);

    puts("boot tests passed");
    return 0;
}
