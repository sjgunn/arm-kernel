#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/apps/top.c"

static char output[10000];
static size_t output_size;
static unsigned cpu_calls;
static unsigned thread_calls;
static unsigned thread_count = 6;
static const char *worker_command;
static uint64_t worker_cpu_us = 350000;
static uint64_t worker_wait_us = 650000;
static uint64_t worker_age_us = 10000000;
static struct cpu_info cpu;
static struct heap_info heap;
static struct kernel_load load;

void app_printf(struct app_context *context, const char *format, ...)
{
    (void)context;
    char line[384];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof line);
    assert(output_size + (size_t)n < sizeof output);
    memcpy(output + output_size, line, (size_t)n);
    output_size += (size_t)n;
    output[output_size] = '\0';
}

void app_print(struct app_context *context, const char *text)
{
    (void)context;
    size_t n = strlen(text);
    assert(output_size + n < sizeof output);
    memcpy(output + output_size, text, n);
    output_size += n;
    output[output_size] = '\0';
}

void kernel_cpu_info(struct cpu_info *info) { cpu_calls++; *info = cpu; }
void kernel_heap_info(struct heap_info *info) { *info = heap; }
void kernel_load_info(struct kernel_load *info) { *info = load; }
bool app_cancelled(struct app_context *context) { (void)context; return false; }
bool app_parse_int(const char *text, uint32_t *value) { (void)text; (void)value; return false; }
void app_sleep(struct app_context *context, uint32_t ms) { (void)context; (void)ms; }
void app_print_begin(struct app_context *context) { (void)context; }
void app_print_end(struct app_context *context) { (void)context; }
bool app_visible(struct app_context *context, uint32_t *generation) { (void)context; (void)generation; return true; }

bool apps_command_line(uint32_t id, char *text, size_t size)
{
    if (id == 5) { snprintf(text, size, "counter 250"); return true; }
    if (id == 6 && worker_command) { snprintf(text, size, "%s", worker_command); return true; }
    return false;
}

unsigned kernel_thread_info(struct thread_info *info, unsigned max)
{
    assert(max >= 6);
    thread_calls++;
    info[0] = (struct thread_info){.id = 1, .name = "console", .state = THREAD_READY, .running = true, .core = 0,
                                   .cpu_us = 100000, .stack_size = 2048, .stack_peak = 800};
    info[1] = (struct thread_info){.id = 5, .name = "counter", .state = THREAD_SLEEPING, .core = 1,
                                   .cpu_us = 222222, .stack_size = 2048, .stack_peak = 132, .heap_bytes = 44};
    info[2] = (struct thread_info){.id = 6, .name = "worker", .state = THREAD_BLOCKED, .core = -1,
                                   .stack_size = 256, .stack_peak = 92, .cpu_us = worker_cpu_us, .cpu_wait_us = worker_wait_us,
                                   .age_us = worker_age_us};
    info[3] = (struct thread_info){.id = 7, .name = "bad", .state = THREAD_OVERFLOWED, .core = 1,
                                   .stack_size = 512, .stack_peak = 512};
    info[4] = (struct thread_info){.id = 2, .name = "idle0", .state = THREAD_READY, .running = true, .idle = true, .core = 0,
                                   .cpu_us = 850000, .stack_size = 128, .stack_peak = 92, .cpu_wait_us = 999999};
    info[5] = (struct thread_info){.id = 3, .name = "idle1", .state = THREAD_READY, .running = true, .idle = true, .core = 1,
                                   .cpu_us = 100000, .stack_size = 128, .stack_peak = 92};
    return thread_count;
}

static void reset(void)
{
    output[0] = '\0';
    output_size = 0;
}

static unsigned occurrences(const char *text, const char *needle)
{
    unsigned count = 0;
    size_t length = strlen(needle);
    while ((text = strstr(text, needle)))
    {
        count++;
        text += length;
    }
    return count;
}

static unsigned visible_width(const char *line)
{
    unsigned width = 0;
    for (; *line && *line != '\n'; line++)
    {
        if (*line == '\x1b' && line[1] == '[')
        {
            line++;
            while (line[1] && line[1] != '\n' && (unsigned char)line[1] < 0x40) line++;
            if (line[1] && line[1] != '\n') line++;
        }
        else if (((unsigned char)*line & 0xc0) != 0x80)
        {
            width++;
        }
    }
    return width;
}

static const char *line_start(const char *text, const char *position)
{
    while (position > text && position[-1] != '\n') position--;
    return position;
}

static void sample(struct task_table *table)
{
    table->count = kernel_thread_info(table->info, KERNEL_MAX_THREAD_INFO);
    kernel_load_info(&table->load);
}

int main(void)
{
    cpu = (struct cpu_info){.chip = "RP2040", .core = "Cortex-M0+", .board = "pico", .serial = "E660123456789ABC",
                            .clock_hz = 400000000, .cores = 2, .ram_bytes = 264 * 1024,
                            .static_ram_bytes = 51000, .scratch_ram_bytes = 8192};
    heap = (struct heap_info){.size = 211000, .used = 8192, .stacks = 6144, .dmesg_bytes = 32000, .quarantined = 512};
    load = (struct kernel_load){.ticks = 1000, .idle = {500, 250}};
    struct app_context context = {0};
    struct task_table table = {0};

    sample(&table);
    render(&context, &table);
    assert(cpu_calls == 1 && thread_calls == 1);
    assert(strstr(output, "6 / 34 threads") && strstr(output, "E660123456789ABC"));
    assert(strstr(output, "╔═══════════╦") && strstr(output, "╠════════╤") && strstr(output, "╚════════╧"));
    assert(occurrences(output, "╔") == 1 && occurrences(output, "╚") == 1);
    assert(visible_width(strstr(output, "╔")) == 128);
    assert(visible_width(line_start(output, strstr(output, "6 / 34 threads"))) == 128);
    assert(visible_width(strstr(output, "╠════════╤")) == 128);
    assert(visible_width(strstr(output, "╚════════╧")) == 128);
    assert(visible_width(line_start(output, strstr(output, " PID"))) == 128);
    assert(visible_width(line_start(output, strstr(output, "counter"))) == 128);
    assert(visible_width(line_start(output, strstr(output, "CPU "))) == 128);
    assert(visible_width(line_start(output, strstr(output, "RAM "))) == 128);
    assert(strstr(output, "counter\x1b[2m 250\x1b[0m"));
    assert(strstr(output, "CPU ") && strstr(output, "C0 ") && strstr(output, "C1 ") && strstr(output, "63%"));
    assert(strstr(output, "67384 / 270336") && strstr(output, "512") && strstr(output, "25%"));
    assert(strstr(output, "PID") && strstr(output, "WAIT ") && !strstr(output, "CPU WAIT%") && strstr(output, "counter\x1b[2m 250"));
    assert(strstr(output, "\x1b[36m│\x1b[0m WAIT \x1b[36m│"));
    const char *worker_row = strstr(output, "worker");
    const char *worker_line = line_start(output, worker_row);
    const char *wait = strstr(worker_line, "   7% ");
    assert(wait && wait < worker_row);
    const char *idle = strstr(output, "idle0");
    const char *idle_line = line_start(output, idle);
    const char *idle_wait = strstr(idle_line, "    - ");
    assert(idle_wait && idle_wait < idle);
    assert(strstr(output, "\x1b[32m 85%") && strstr(output, "\x1b[31m 10%"));
    size_t full_size = output_size;

    reset();
    load.ticks = 2000; load.idle[0] = 1500; load.idle[1] = 1250;
    worker_cpu_us += 100000;
    worker_wait_us += 900000;
    worker_age_us += 1000000;
    uint32_t saved_id = table.shown_id[2];
    uint64_t saved_cpu = table.shown_cpu_us[2];
    table.shown_id[2] = table.shown_id[3]; table.shown_id[3] = saved_id;
    table.shown_cpu_us[2] = table.shown_cpu_us[3]; table.shown_cpu_us[3] = saved_cpu;
    sample(&table);
    render(&context, &table);
    assert(cpu_calls == 1 && thread_calls == 2);
    assert(output_size < full_size);
    assert(!strstr(output, "╔═══════════╦") && !strstr(output, "╠════════╤") && !strstr(output, "╚════════╧"));
    assert(occurrences(output, "╔") == 0 && occurrences(output, "╚") == 0);
    assert(strstr(output, "\x1b[2;1H") && strstr(output, "\x1b[4;1H") && strstr(output, "\x1b[11;1H\x1b[2K"));
    assert(strstr(output, "6 / 34 threads") && strstr(output, "CPU ") && strstr(output, "counter\x1b[2m 250"));
    worker_row = strstr(output, "worker");
    worker_line = line_start(output, worker_row);
    wait = strstr(worker_line, "  14% ");
    assert(wait && wait < worker_row);
    const char *bad = strstr(output, "bad");
    const char *bad_line = line_start(output, bad);
    wait = strstr(bad_line, "   0% ");
    assert(wait && wait < bad);

    reset();
    thread_count = 4;
    sample(&table);
    render(&context, &table);
    assert(strstr(output, "\x1b[15;1H\x1b[2K") && strstr(output, "\x1b[16;1H\x1b[2K") && strstr(output, "\x1b[17;1H\x1b[2K"));
    assert(strstr(output, "╚════════╧"));

    reset();
    table.drawn = false;
    sample(&table);
    render(&context, &table);
    assert(strstr(output, "\x1b[2J") && strstr(output, "╔═══════════╦"));

    reset();
    table.shown_at_tick = 0;
    load = (struct kernel_load){0};
    sample(&table);
    render(&context, &table);
    assert(strstr(output, "CPU ") && strstr(output, "0%"));

    reset();
    table.shown_id[2] = 0;
    sample(&table);
    render(&context, &table);
    worker_row = strstr(output, "worker");
    worker_line = line_start(output, worker_row);
    wait = strstr(worker_line, "  14% ");
    assert(wait && wait < worker_row);

    reset();
    worker_age_us = 0;
    sample(&table);
    render(&context, &table);
    worker_row = strstr(output, "worker");
    worker_line = line_start(output, worker_row);
    wait = strstr(worker_line, "   0% ");
    assert(wait && wait < worker_row);
    worker_age_us = 11000000;

    reset();
    worker_wait_us = worker_age_us;
    sample(&table);
    render(&context, &table);
    worker_row = strstr(output, "worker");
    worker_line = line_start(output, worker_row);
    wait = strstr(worker_line, " 100% ");
    assert(wait && wait < worker_row);
    assert(visible_width(worker_line) == 128);

    reset();
    worker_command = "worker --mode=very-long-argument-xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
    table.drawn = false;
    sample(&table);
    render(&context, &table);
    assert(strstr(output, "worker\x1b[2m --mode=very-long-argument"));
    const char *worker = strstr(output, "worker");
    assert(worker && strstr(worker, "...") && !strstr(worker, worker_command));
    assert(visible_width(line_start(output, worker)) == 128);

    puts("top tests passed");
    return 0;
}
