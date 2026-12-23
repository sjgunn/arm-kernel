#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main thread_main
#include "../src/apps/thread.c"
#undef main

static uint32_t now;
static bool cancelled, worker_cancelled;
static unsigned worker_checks, stop_after_checks, tick_calls;
static bool end_after_tick;
static unsigned created, limit = 50;
static bool alive[64];
static char output[1024];
static size_t used;
static uint8_t memory[4096] __attribute__((aligned(8)));
static struct worker *workers[50];
static uint32_t initial_counts[50];
static float initial_f_counts[50];

void *kernel_malloc(size_t size)
{
    assert(size <= sizeof memory);
    return memory;
}

void kernel_free(void *allocation)
{
    assert(allocation == memory);
}

uint32_t kernel_ticks(void)
{
    tick_calls++;
    if (end_after_tick)
    {
        now += THREAD_TEST_DURATION_MS / KERNEL_TICK_MS;
    }

    return now;
}

uint32_t process_current_id(void)
{
    return 1;
}

bool process_cancelled(void)
{
    return cancelled;
}

bool thread_cancelled(void)
{
    worker_checks++;
    return worker_cancelled || (stop_after_checks && worker_checks > stop_after_checks);
}

bool thread_exists(uint32_t id)
{
    return id < 64 && alive[id];
}

uint32_t thread_spawn(const char *name, thread_entry_t entry, void *arg, size_t stack_size)
{
    assert(strncmp(name, "load", 4) == 0 && entry && arg && stack_size == WORKER_STACK && stack_size >= 512);
    if (created >= limit)
    {
        return 0;
    }

    workers[created] = arg;
    workers[created]->counter = initial_counts[created];
    workers[created]->f_counter = initial_f_counts[created];
    uint32_t id = 10 + created++;
    alive[id] = true;
    return id;
}

bool thread_cancel(uint32_t id)
{
    bool existed = thread_exists(id);
    alive[id] = false;
    return existed;
}

void thread_sleep(uint32_t ms)
{
    now += ms / KERNEL_TICK_MS;
}

bool process_parse_int(const char *text, uint32_t *value)
{
    if (!text || !*text)
    {
        return false;
    }

    uint32_t parsed = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        parsed = parsed * 10 + (uint32_t)(*text - '0');
    }

    if (!parsed)
    {
        return false;
    }

    *value = parsed;
    return true;
}

void process_print(const char *text)
{
    size_t length = strlen(text);
    assert(used + length < sizeof output);
    memcpy(output + used, text, length);
    used += length;
    output[used] = '\0';
}

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
    used += (size_t)length;
}

static void reset(void)
{
    now = 0;
    cancelled = worker_cancelled = false;
    worker_checks = stop_after_checks = tick_calls = 0;
    end_after_tick = false;
    created = 0;
    limit = 50;
    memset(initial_counts, 0, sizeof initial_counts);
    memset(initial_f_counts, 0, sizeof initial_f_counts);
    memset(alive, 0, sizeof alive);
    alive[1] = true;
    output[0] = '\0';
    used = 0;
}

int main(void)
{
    reset();
    char *args[] = {"thread", "-n", "3"};
    assert(app_thread.entry(3, args) == EXIT_SUCCESS);
    assert(created == 3 && strstr(output, "3 worker") && strstr(output, "counter 0"));
    assert(strstr(output, "f_counter 0.0000"));
    assert(!alive[10] && !alive[11] && !alive[12]);

    reset();
    initial_counts[0] = 7;
    initial_counts[1] = 11;
    initial_counts[2] = 13;
    initial_f_counts[0] = 1.25f;
    initial_f_counts[1] = 2.5f;
    initial_f_counts[2] = 3.75f;
    assert(app_thread.entry(3, args) == EXIT_SUCCESS);
    assert(strstr(output, "counter 31"));
    assert(strstr(output, "f_counter 7.5000"));

    reset();
    initial_counts[0] = UINT32_MAX;
    initial_counts[1] = 2;
    assert(app_thread.entry(3, args) == EXIT_SUCCESS);
    assert(strstr(output, "counter 4294967297"));

    reset();
    limit = 0;
    assert(app_thread.entry(1, args) == EXIT_FAILURE);
    assert(strstr(output, "no workers"));

    reset();
    struct thread_test *test = (struct thread_test *)memory;
    memset(test, 0, sizeof *test);
    test->parent = 1;
    test->start = 0;
    struct worker context = {.test = test};
    stop_after_checks = 2;
    worker(&context);
    assert(context.counter == 2 * WORKER_BATCH);
    assert(context.f_counter > 0.20f && context.f_counter < 0.21f);
    assert(worker_checks == 3 && tick_calls == 2);

    reset();
    struct worker second = {.test = test};
    context.counter = 0;
    context.f_counter = 0;
    stop_after_checks = 1;
    worker(&context);
    worker_checks = 0;
    worker(&second);
    assert(context.counter == WORKER_BATCH && second.counter == WORKER_BATCH);
    assert(context.f_counter > 0.10f && context.f_counter < 0.11f);
    assert(second.f_counter == context.f_counter);

    reset();
    memset(test, 0, sizeof *test);
    test->parent = 1;
    context.counter = 0;
    worker_cancelled = true;
    worker(&context);
    assert(context.counter == 0 && tick_calls == 0);

    reset();
    memset(test, 0, sizeof *test);
    test->parent = 1;
    alive[1] = false;
    worker(&context);
    assert(context.counter == 0 && tick_calls == 0);

    reset();
    memset(test, 0, sizeof *test);
    test->parent = 1;
    end_after_tick = true;
    worker(&context);
    assert(context.counter == WORKER_BATCH);
    assert(worker_checks == 1 && tick_calls == 1);
    puts("thread tests passed");
}
