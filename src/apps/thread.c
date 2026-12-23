#include <stdio.h>
#include <string.h>

#include "../process.h"
#include "../kernel.h"

#define WORKER_STACK 256
#define THREAD_TEST_DURATION_MS 20000
#define WORKER_COUNT 5

struct load_worker
{
    uint32_t id;
    unsigned index;
    char name[8];
};

struct load_run
{
    struct kernel_mutex lock;
    bool active;
    bool stop;
    uint32_t parent;
    uint32_t start;
    unsigned count;
    struct load_worker workers[WORKER_COUNT];
};

static struct load_run run;

static bool should_stop(void)
{
    kernel_mutex_lock(&run.lock);
    bool stop = run.stop;
    uint32_t parent = run.parent;
    kernel_mutex_unlock(&run.lock);
    return stop || thread_cancelled() || !thread_exists(parent);
}

static void worker()
{
    for (;;)
    {
        if (should_stop())
        {
            return;
        }

        uint32_t now = kernel_ticks();
        uint32_t elapsed = (uint32_t)(now - run.start) * KERNEL_TICK_MS;
        if (elapsed >= THREAD_TEST_DURATION_MS)
        {
            return;
        }
    }
}

static bool workers_done_locked(void)
{
    bool done = true;
    for (unsigned i = 0; i < run.count; i++)
    {
        if (thread_exists(run.workers[i].id))
        {
            done = false;
        }
    }

    return done;
}

static bool workers_done(void)
{
    kernel_mutex_lock(&run.lock);
    bool done = workers_done_locked();
    kernel_mutex_unlock(&run.lock);
    return done;
}

static void stop_workers(void)
{
    kernel_mutex_lock(&run.lock);
    run.stop = true;
    kernel_mutex_unlock(&run.lock);

    while (!workers_done())
    {
        if (thread_cancelled())
        {
            thread_yield();
        }

        else
        {
            thread_sleep(10);
        }
    }
}

static int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "test") != 0)
    {
        process_printf("%s", process_thread.usage);
        return 0;
    }

    kernel_mutex_lock(&run.lock);
    if (run.active && (thread_exists(run.parent) || !workers_done_locked()))
    {
        kernel_mutex_unlock(&run.lock);
        process_printf("thread test already running\n");
        return 0;
    }

    run.start = kernel_ticks();
    run.active = true;
    run.stop = false;
    run.parent = thread_current_id();
    run.count = 0;
    memset(run.workers, 0, sizeof run.workers);
    kernel_mutex_unlock(&run.lock);

    for (unsigned i = 0; i < WORKER_COUNT; i++)
    {
        struct load_worker *w = &run.workers[i];
        w->index = i;
        snprintf(w->name, sizeof w->name, "load%02u", i);

        struct thread *t = thread_create_sized(w->name, worker, w, WORKER_STACK);
        if (!t)
        {
            break;
        }

        kernel_mutex_lock(&run.lock);
        w->id = t->id;
        run.count++;
        kernel_mutex_unlock(&run.lock);
    }

    process_printf("thread test: %u workers, 20 s\n", run.count);

    if (!run.count)
    {
        kernel_mutex_lock(&run.lock);
        run.active = false;
        kernel_mutex_unlock(&run.lock);
        return 0;
    }

    for (;;)
    {
        if (process_cancelled())
        {
            break;
        }

        if ((uint32_t)(kernel_ticks() - run.start) * KERNEL_TICK_MS >= THREAD_TEST_DURATION_MS)
        {
            break;
        }

        thread_sleep(100);
    }

    stop_workers();

    kernel_mutex_lock(&run.lock);
    run.active = false;
    kernel_mutex_unlock(&run.lock);

    process_printf("thread test %s\n", process_cancelled() ? "stopped" : "done");
    return 0;
}

const struct process process_thread = {
    .name = "thread",
    .help = "test: run 5 threads to saturate CPU load for 20 seconds",
    .usage = "usage: thread test\n",
    .stack_size = 2048,
    .entry = main,
};
