#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main thread_main
#include "../src/apps/thread.c"
#undef main

static uint32_t now;
static bool auto_tick;
static bool alive[100];
static unsigned max_workers = KERNEL_MAX_THREADS;
static unsigned created;
static bool cancelled;
static bool worker_cancelled;
static char output[512];
static size_t output_size;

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

uint32_t kernel_ticks(void)
{
    if (auto_tick)
    {
        now++;
    }

    return now;
}

uint32_t thread_current_id(void)
{
    return 1;
}

bool thread_exists(uint32_t id)
{
    return id < 100 && alive[id];
}

bool thread_create_sized_id_reserve(const char *name, thread_entry_t entry, void *arg, size_t size, uint32_t *id, unsigned reserve)
{
    assert(strcmp(name, "load00") == 0 || strncmp(name, "load", 4) == 0);
    assert(entry && arg && size == WORKER_STACK);
    assert(!run.ready);
    assert(reserve == 1);
    if (created + reserve >= max_workers)
    {
        return false;
    }

    *id = 10 + created++;
    alive[*id] = true;
    return true;
}

void thread_sleep(uint32_t ms)
{
    now += ms / KERNEL_TICK_MS;
    if (run.stop)
    {
        for (unsigned i = 0; i < run.count; i++)
        {
            alive[run.workers[i].id] = false;
        }
    }
}

void thread_yield(void)
{
    thread_sleep(KERNEL_TICK_MS);
}

bool process_cancelled(void)
{
    return cancelled;
}

bool thread_cancelled(void)
{
    return cancelled || worker_cancelled;
}

void process_sleep(uint32_t ms)
{
    thread_sleep(ms);
}

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output + output_size, sizeof output - output_size, format, args);
    va_end(args);
    assert(n > 0 && (size_t)n < sizeof output - output_size);
    output_size += (size_t)n;
}

static void reset(void)
{
    memset(&run, 0, sizeof run);
    memset(alive, 0, sizeof alive);
    alive[1] = true;
    created = 0;
    cancelled = false;
    worker_cancelled = false;
    now = 0;
    auto_tick = false;
    max_workers = KERNEL_MAX_THREADS;
    output[0] = '\0';
    output_size = 0;
}

int main(void)
{
    reset();
    assert(thread_test_duty(0) == 0);
    assert(thread_test_duty(100) == 0);
    assert(thread_test_duty(1000) == 35);
    assert(thread_test_duty(1250) == 47);
    assert(thread_test_duty(2400) == 100);
    assert(thread_test_duty(2500) == 100);
    assert(thread_test_duty(2600) == 100);
    assert(thread_test_duty(3750) == 53);
    assert(thread_test_duty(4999) == 0);
    assert(thread_test_duty(5000) == 0);
    assert(thread_test_duty(7500) == 100);
    assert(thread_test_duty(15000) == 0);
    assert(thread_test_duty(20000) == 0);
    assert(thread_test_offset(0, 0) == 0);
    assert(thread_test_offset(0, 1) == 0);
    assert(thread_test_offset(0, 5) == 0);
    assert(thread_test_offset(1, 5) == 1000);
    assert(thread_test_offset(2, 5) == 2000);
    assert(thread_test_offset(4, 5) == 4000);
    assert(thread_test_offset(1, 3) == 1700);
    assert(thread_test_offset(2, 3) == 3300);
    assert(thread_test_duty(thread_test_offset(0, 2)) == 0);
    assert(thread_test_duty(thread_test_offset(1, 2)) == 100);

    // The app retries until creation fails, keeps the console and itself out
    // of the worker count, and stops the workers on graceful cancellation.
    char *args[] = {"thread", "test"};
    struct process_context context = {.argc = 2, .argv = args};
    max_workers = 5;
    process_thread.entry(context.argc, context.argv);
    assert(created == 4 && strstr(output, "4 workers"));
    assert(strstr(output, "done") && !run.active && run.count == 4);
    assert(run.ready);
    for (unsigned i = 0; i < run.count; i++)
    {
        assert(run.workers[i].index == i);
        static const unsigned offsets[] = {0, 1300, 2500, 3800};
        assert(thread_test_offset(i, run.count) == offsets[i]);
    }

    assert(now >= THREAD_TEST_DURATION_MS);
    for (unsigned i = 0; i < run.count; i++)
    {
        assert(!alive[run.workers[i].id]);
    }

    reset();
    max_workers = 0;
    process_thread.entry(context.argc, context.argv);
    assert(created == 0 && strstr(output, "0 workers") && !run.active);

    reset();
    max_workers = 3;
    cancelled = true;
    process_thread.entry(context.argc, context.argv);
    assert(created == 2 && strstr(output, "stopped") && !run.active);
    assert(!alive[10] && !alive[11]);

    reset();
    max_workers = KERNEL_MAX_THREADS;
    process_thread.entry(context.argc, context.argv);
    assert(created == KERNEL_MAX_THREADS - 1);
    assert(run.count == KERNEL_MAX_THREADS - 1);

    // The actual worker exits at the 20-second boundary, not when its own
    // duty window happens to finish.
    reset();
    run.active = true;
    run.ready = true;
    run.count = 1;
    run.parent = 1;
    run.start = 0;
    now = 19999;
    auto_tick = true;
    worker(&run.workers[0]);
    assert(now >= 20000);

    reset();
    run.active = true;
    run.parent = 1;
    run.ready = false;
    now = 0;
    auto_tick = true;
    worker_cancelled = true;
    worker(&run.workers[0]);
    assert(now == 0);

    puts("thread test passed");
    return 0;
}
