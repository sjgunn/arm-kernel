#include "process.h"
#include "apps/blink_hw.h"
#include "apps/reboot.h"
#include "apps/top.h"
#include "console.h"
#include "kernel.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char output[8192];
static size_t output_size;
static uint32_t next_id = 10;
static bool alive[100];
static bool cancelled[100];
static uint32_t current_id;
static void (*entries[100])(void *);
static void *arguments[100];
static size_t sizes[100];
static unsigned locks;
static uint32_t ticks;
static unsigned heap_allocations;
static bool blink_test_mode;
static unsigned blink_ticks;
static uint32_t blink_generation;
static int32_t blink_alarm = 100;
static bool blink_cancelled;
static bool led_on;
static unsigned led_toggles;
static unsigned signals;
static unsigned reboot_calls;
static unsigned usbboot_calls;

static void write_output(const char *text)
{
    size_t n = strlen(text);
    assert(output_size + n < sizeof output);
    memcpy(output + output_size, text, n);
    output_size += n;
    output[output_size] = '\0';
}

static void clear_output(void)
{
    output[0] = '\0';
    output_size = 0;
}

static void lock(void)
{
    locks++;
}

static void unlock(void)
{
    assert(locks);
    locks--;
}

bool thread_create_sized_id(const char *name, thread_entry_t entry, void *arg, size_t size, uint32_t *id)
{
    (void)name;
    if (next_id == 99)
    {
        return false;
    }

    *id = next_id++;
    alive[*id] = true;
    entries[*id] = entry;
    arguments[*id] = arg;
    sizes[*id] = size;
    return true;
}

bool thread_create_sized_id_reserve(const char *name, thread_entry_t entry, void *arg, size_t size, uint32_t *id, unsigned reserve)
{
    (void)reserve;
    return thread_create_sized_id(name, entry, arg, size, id);
}

bool thread_kill(uint32_t id)
{
    if (id >= 100 || !alive[id])
    {
        return false;
    }

    alive[id] = false;
    return true;
}

bool thread_cancel(uint32_t id)
{
    if (id >= 100 || !alive[id])
    {
        return false;
    }

    cancelled[id] = true;
    return true;
}

bool thread_cancelled(void)
{
    return current_id < 100 && cancelled[current_id];
}

bool thread_cancel_requested(uint32_t id)
{
    return id < 100 && cancelled[id];
}

bool thread_is_idle(uint32_t id)
{
    return id == 2 || id == 3;
}

bool thread_exists(uint32_t id)
{
    return id < 100 && alive[id];
}

uint32_t thread_current_id(void)
{
    return current_id;
}

void thread_sleep(uint32_t ms)
{
    ticks += ms;
}

void thread_yield(void)
{
}

void kernel_mutex_lock(struct kernel_mutex *mutex)
{
    assert(!mutex->owner);
    mutex->owner = (struct thread *)1;
}

void kernel_mutex_unlock(struct kernel_mutex *mutex)
{
    assert(mutex->owner);
    mutex->owner = NULL;
}

void kernel_semaphore_signal(struct kernel_semaphore *semaphore)
{
    semaphore->count++;
    signals++;
}

bool kernel_semaphore_try_wait(struct kernel_semaphore *semaphore)
{
    if (!semaphore->count)
    {
        return false;
    }

    semaphore->count--;
    return true;
}

bool kernel_semaphore_wait_cancelable(struct kernel_semaphore *semaphore)
{
    if (thread_cancelled())
    {
        return false;
    }

    if (blink_test_mode && !semaphore->count)
    {
        if (++blink_ticks > 2)
        {
            cancelled[current_id] = true;
            return false;
        }

        blink_alarm_fired(blink_generation);
    }

    return kernel_semaphore_try_wait(semaphore);
}

bool blink_led_init(void)
{
    return true;
}

void blink_led_set(bool on)
{
    led_on = on;
    led_toggles++;
}

int32_t blink_alarm_schedule(uint32_t period, uint32_t generation)
{
    (void)period;
    blink_generation = generation;
    return blink_alarm;
}

void blink_alarm_cancel(int32_t id)
{
    assert(id == blink_alarm);
    blink_cancelled = true;
}

void process_reboot_system(void)
{
    reboot_calls++;
}

void process_reboot_usb(void)
{
    usbboot_calls++;
}

uint32_t kernel_ticks(void)
{
    return ticks;
}

void *kernel_malloc(size_t size)
{
    heap_allocations++;
    return malloc(size);
}

void kernel_free(void *memory)
{
    free(memory);
}

void kernel_heap_info(struct heap_info *heap)
{
    *heap = (struct heap_info){.size = 10000, .used = 1234, .stacks = 512, .peak = 2345, .quarantined = 128};
}

unsigned kernel_thread_info(struct thread_info *info, unsigned max)
{
    if (max < 3)
    {
        return 0;
    }

    info[0] = (struct thread_info){.id = 1, .name = "console", .state = THREAD_READY, .running = true, .core = 0, .cpu_us = 123456, .stack_size = 2048, .stack_peak = 800};
    info[1] = (struct thread_info){.id = 2, .name = "worker", .state = THREAD_SLEEPING, .core = -1, .cpu_us = 222222, .stack_size = 512, .stack_peak = 132, .heap_bytes = 44};
    if (!current_id)
    {
        return 2;
    }

    // The app taking the snapshot, so that its command line can be looked up
    info[2] = (struct thread_info){.id = current_id, .name = "top", .state = THREAD_READY, .running = true, .core = 1, .cpu_us = 5000, .stack_size = 4096, .stack_peak = 1500};
    return 3;
}

void kernel_cpu_info(struct cpu_info *cpu)
{
    *cpu = (struct cpu_info){.chip = "RP2040", .core = "Cortex-M0+", .board = "pico", .serial = "E660C0D1C7921E28", .clock_hz = 125000000, .cores = 2};
}

// Core 0 is idle for half of the ticks, core 1 for all of them
uint32_t kernel_idle_ticks(unsigned core)
{
    return core ? ticks : ticks / 2;
}

static void shell_echo(struct console *console, int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
    {
        console_printf(console, "%s ", argv[i]);
    }

    console_write(console, "\n");
}

static void shell_help(struct console *console, int argc, char **argv)
{
    if (argc == 2)
    {
        process_describe(console, argv[1]);
    }

    else
    {
        process_help(console);
    }
}

static void shell_threads(struct console *console, int argc, char **argv)
{
    (void)argc;
    (void)argv;
    top_snapshot_console(console);
}

static const struct console_command commands[] = {
    {"echo", "echo arguments", shell_echo},
    {"help", "list commands", shell_help},
    {"threads", "one snapshot", shell_threads},
};

static void feed(struct console *console, const char *text)
{
    for (; *text; text++)
    {
        console_feed(console, *text);
    }
}

static void finish(uint32_t id)
{
    assert(alive[id]);
    alive[id] = false;
}

static void run(uint32_t id)
{
    assert(alive[id]);
    current_id = id;
    entries[id](arguments[id]);
    current_id = 0;
    finish(id);
}

int main(void)
{
    struct console console;
    setvbuf(stdout, NULL, _IONBF, 0);
    console_init(&console, commands, 3, write_output);
    console.fallback = process_command;
    processes_init(commands, 3, 1, lock, unlock, write_output);

    clear_output();
    feed(&console, "counter 100 2\n");
    assert(console.suppress_prompt && next_id == 11 && sizes[10] == 2048);
    assert(process_input(&console, 'a'));
    assert(process_input(&console, '\r'));
    assert(process_input(&console, '\n'));
    assert(process_input(&console, 'r'));
    clear_output();
    run(10);
    process_poll(&console);
    assert(!console.suppress_prompt && strstr(output, "> ") && strstr(output, "counter reset"));

    clear_output();
    feed(&console, "run counter 100\n");
    assert(!console.suppress_prompt && strstr(output, "started counter (id 11)"));
    assert(strstr(output, "> "));
    assert(!process_input(&console, 'x'));
    clear_output();
    feed(&console, "kill 11\n");
    assert(strstr(output, "stop requested for 11") && alive[11] && cancelled[11]);
    clear_output();
    feed(&console, "kill -9 11\n");
    assert(strstr(output, "killed 11") && !alive[11]);
    process_poll(&console);
    assert(!console.suppress_prompt);

    clear_output();
    feed(&console, "counter --help\n");
    assert(!console.suppress_prompt && strstr(output, "usage: counter"));
    clear_output();
    feed(&console, "help counter\n");
    assert(strstr(output, "usage: counter") && strstr(output, "stack 2048"));
    clear_output();
    feed(&console, "help thread\n");
    assert(strstr(output, "20 seconds") && strstr(output, "5-second sine wave"));
    clear_output();
    feed(&console, "help heap\n");
    assert(strstr(output, "heap test") && strstr(output, "16 KiB"));
    clear_output();
    feed(&console, "counter\n");
    assert(process_input(&console, '?'));
    assert(strstr(output, "usage: counter"));
    assert(process_input(&console, 'h'));
    assert(process_input(&console, 'e'));
    assert(process_input(&console, 'l'));
    assert(process_input(&console, 'p'));
    assert(process_input(&console, '\n'));
    assert(strstr(output, "p pauses/resumes"));
    assert(process_input(&console, 'q'));
    assert(alive[12] && cancelled[12] && console.suppress_prompt);
    clear_output();
    run(12);
    process_poll(&console);
    assert(!console.suppress_prompt && strstr(output, "counter stopped") && strstr(output, "> "));

    clear_output();
    feed(&console, "counter\n");
    assert(console.suppress_prompt);
    assert(process_input(&console, 0x03));
    assert(alive[13] && cancelled[13]);
    assert(process_input(&console, 0x03));
    assert(!alive[13] && strstr(output, "^C") && strstr(output, "> "));
    process_poll(&console);

    clear_output();
    feed(&console, "counter\n");
    assert(process_input(&console, 'q'));
    assert(alive[14] && cancelled[14] && strstr(output, "q\n"));
    clear_output();
    run(14);
    process_poll(&console);
    assert(strstr(output, "counter stopped") && strstr(output, "> "));

    clear_output();
    feed(&console, "kill 1\n");
    assert(strstr(output, "cannot kill"));
    clear_output();
    feed(&console, "kill -2\n");
    assert(strstr(output, "usage: kill"));
    clear_output();
    feed(&console, "kill 4294967296\n");
    assert(strstr(output, "usage: kill"));

    clear_output();
    feed(&console, "run echo hello\n");
    assert(strstr(output, "started echo (id 15)"));
    clear_output();
    run(15);
    assert(strstr(output, "hello "));
    process_poll(&console);

    clear_output();
    feed(&console, "run --stack 4096 counter 100\n");
    assert(strstr(output, "started counter (id 16)") && sizes[16] == 4096);
    finish(16);
    process_poll(&console);

    clear_output();
    feed(&console, "counter --stack 1024 100\n");
    assert(console.suppress_prompt && sizes[17] == 1024);
    assert(process_input(&console, 'q'));
    run(17);
    process_poll(&console);

    clear_output();
    feed(&console, "missing\n");
    assert(strstr(output, "unknown command: missing"));

    clear_output();
    feed(&console, "threads\n");
    assert(strstr(output, " PID | STATE") && strstr(output, "| COMMAND") && !strstr(output, "\x1b[2J"));
    assert(strstr(output, "|    - |") && strstr(output, "| worker\n")); // not run yet: no core; plain thread name
    assert(strstr(output, "Mem  [") && !strstr(output, "CPU0") && !strstr(output, "top - up"));

    clear_output();
    next_id = 99;
    feed(&console, "counter\n");
    assert(!console.suppress_prompt && strstr(output, "could not start app") && strstr(output, "> "));

    next_id = 20;
    clear_output();
    unsigned before_top = heap_allocations;
    feed(&console, "top -n 2 -d 0.5 -b\n");
    assert(console.suppress_prompt && sizes[20] == 4096);
    clear_output();
    run(20);
    process_poll(&console);
    assert(!console.suppress_prompt && strstr(output, "3 threads, refresh 500 ms"));
    assert(strstr(output, "RP2040 (pico), 2 x Cortex-M0+ @ 125 MHz, serial E660C0D1C7921E28\n"));
    // Second table: 500 ticks later, core 0 idle for 250 of them and core 1 for all 500
    assert(strstr(output, "CPU0 [||||||||||||||||||||                    ]  50%\n"));
    assert(strstr(output, "CPU1 [                                        ]   0%\n"));
    // 1234 of 10000 bytes: 12%, which is 5 of the bar's 40 places
    assert(strstr(output, "Mem  [|||||                                   ]  12%  1234 / 10000 bytes, 512 in stacks, 128 quarantined\n"));
    assert(!strstr(output, "2345")); // the peak is no longer shown
    assert(strstr(output, "------+----------+------+------+-------------+-------------+--------+----------------\n"));
    assert(strstr(output, "    1 | running  |    0 |"));
    assert(strstr(output, "|   800/ 2048 |      0 | console\n"));
    assert(strstr(output, "|   132/  512 |     44 | worker\n"));
    assert(strstr(output, "| top -n 2 -d 0.5 -b\n")); // an app shows its arguments
    assert(!strstr(output, "\x1b[2J"));
    assert(strstr(output, "> "));
    assert(heap_allocations == before_top);

    clear_output();
    feed(&console, "top -n 1\n");
    clear_output();
    run(21);
    process_poll(&console);
    assert(strstr(output, "\x1b[2J") && strstr(output, "\x1b[?2026l"));

    clear_output();
    feed(&console, "run top -n 1\n");
    assert(!console.suppress_prompt && strstr(output, "started top (id 22)"));
    clear_output();
    run(22);
    process_poll(&console);
    assert(strstr(output, "refresh 1000 ms") && strstr(output, "| top -n 1\n") && !strstr(output, "\x1b[2J"));

    next_id = 30;
    blink_test_mode = true;
    blink_ticks = 0;
    led_toggles = 0;
    blink_cancelled = false;
    clear_output();
    feed(&console, "blink 100\n");
    assert(console.suppress_prompt && sizes[30] == 512);
    run(30);
    process_poll(&console);
    assert(!led_on && led_toggles >= 3 && blink_cancelled);
    assert(!console.suppress_prompt);
    uint32_t old_generation = blink_generation - 1;
    unsigned old_signals = signals;
    blink_alarm_fired(old_generation);
    assert(signals == old_signals);
    blink_test_mode = false;

    clear_output();
    feed(&console, "reboot extra\n");
    assert(strstr(output, "usage: reboot") && reboot_calls == 0);
    clear_output();
    feed(&console, "reboot\n");
    assert(reboot_calls == 1 && strstr(output, "rebooting"));
    clear_output();
    feed(&console, "usbboot extra\n");
    assert(strstr(output, "usage: usbboot") && usbboot_calls == 0);
    clear_output();
    feed(&console, "usbboot\n");
    assert(usbboot_calls == 1 && strstr(output, "entering USB boot mode"));
    clear_output();
    feed(&console, "help usbboot\n");
    assert(strstr(output, "BOOTSEL"));

    clear_output();
    feed(&console, "blink 100\n");
    assert(blink_generation != old_generation);
    old_signals = signals;
    blink_alarm_fired(old_generation);
    assert(signals == old_signals);
    cancelled[31] = true;
    run(31);
    process_poll(&console);

    clear_output();
    feed(&console, "thread nope\n");
    assert(console.suppress_prompt);
    clear_output();
    run(32);
    process_poll(&console);
    assert(strstr(output, "usage: thread test"));

    assert(locks == 0);
    puts("app tests passed");
    return 0;
}
