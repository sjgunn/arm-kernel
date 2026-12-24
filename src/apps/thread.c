#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../process.h"
#include "../kernel.h"

#define WORKER_STACK 512 // includes the Cortex-M33 eager FP context save
#define THREAD_TEST_DURATION_MS 20000
#define MAX_WORKERS 50
#define WORKER_BATCH 1024

const struct process app_thread;
struct thread_test;

struct worker
{
    struct thread_test *test;
    uint32_t id;
    volatile uint32_t counter;
    int32_t primes;
    float f_counter;
    char name[16];
} __attribute__((aligned(8)));

_Static_assert(sizeof(struct worker) >= 32, "worker counters need separate 32-byte slots");

struct thread_test
{
    uint32_t parent;
    uint32_t start;
    struct worker workers[];
};

static bool is_prime(uint32_t n)
{
    if (n < 2)
    {
        return false;
    }

    if (n == 2)
    {
        return true;
    }

    if ((n & 1) == 0)
    {
        return false;
    }

    for (uint32_t divisor = 3; divisor <= n / divisor; divisor += 2)
    {
        if (n % divisor == 0)
        {
            return false;
        }
    }

    return true;
}

static void worker(void *arg)
{
    struct worker *w = arg;
    struct thread_test *test = w->test;
    for (;;)
    {
        if (process_cancelled() || !process_exists(test->parent))
        {
            return;
        }

        for (unsigned i = 0; i < WORKER_BATCH; i++)
        {
            volatile float step = 0.1f;
            w->counter++;
            w->f_counter += step;

            if (is_prime(w->counter))
            {
                w->primes++;
            }
        }

        uint32_t now = kernel_ticks();
        uint32_t elapsed = (uint32_t)(now - test->start) * KERNEL_TICK_MS;
        if (elapsed >= THREAD_TEST_DURATION_MS)
        {
            return;
        }
    }
}

static int main(int argc, char **argv)
{
    uint32_t threads = 1;
    if (argc == 3 && strcmp(argv[1], "-n") == 0)
    {
        if (!process_parse_int(argv[2], &threads) || threads > MAX_WORKERS)
        {
            process_print(app_thread.usage);
            return EXIT_FAILURE;
        }
    }

    else if (argc == 2)
    {
        if (!process_parse_int(argv[1], &threads) || threads > MAX_WORKERS)
        {
            process_print(app_thread.usage);
            return EXIT_FAILURE;
        }
    }

    else if (argc != 1)
    {
        process_print(app_thread.usage);
        return EXIT_FAILURE;
    }

    struct thread_test *test = kernel_malloc(sizeof *test + threads * sizeof(struct worker));
    if (!test)
    {
        process_print("thread: not enough process heap\n");
        return EXIT_FAILURE;
    }

    memset(test, 0, sizeof *test + threads * sizeof(struct worker));
    test->parent = process_current_id();
    test->start = kernel_ticks();
    uint32_t count = 0;

    // Start threads
    for (unsigned i = 0; i < threads; i++)
    {
        struct worker *w = &test->workers[i];
        w->test = test;
        snprintf(w->name, sizeof w->name, "load%02u", i);
        w->id = thread_spawn(w->name, worker, w, WORKER_STACK);
        if (!w->id)
        {
            break;
        }

        count++;
    }

    // Early exit if no threads could be started
    if (!count)
    {
        process_printf("thread: no workers could be started\n");
        kernel_free(test);
        return EXIT_FAILURE;
    }

    // Run for 20 seconds
    process_printf("Thread test: %lu worker(s), 20 s\n", (unsigned long)count);
    while (!process_cancelled())
    {
        if ((uint32_t)(kernel_ticks() - test->start) * KERNEL_TICK_MS >= THREAD_TEST_DURATION_MS)
        {
            break;
        }

        thread_sleep(100);
    }

    // Cancel all threads after the test duration
    for (unsigned i = 0; i < count; i++)
    {
        struct worker *w = &test->workers[i];
        process_cancel(w->id);
    }

    if (!process_cancelled())
    {
        bool alive;
        do
        {
            alive = false;
            for (unsigned i = 0; i < count; i++)
            {
                if (process_exists(test->workers[i].id))
                {
                    alive = true;
                    break;
                }
            }

            if (alive)
            {
                thread_sleep(10);
            }
        } while (alive && !process_cancelled());
    }

    // Print final counter value
    uint64_t counter = 0;
    double f_counter = 0;
    uint32_t primes = 0;
    for (unsigned i = 0; i < count; i++)
    {
        counter += test->workers[i].counter;
        f_counter += (double)test->workers[i].f_counter;
        primes += test->workers[i].primes;
    }

    process_printf("Thread test %s\n", process_cancelled() ? "stopped" : "done");
    process_printf("Thread count %lu; counter %llu; f_counter %.1f, primes %lu\n", (unsigned long)count, (unsigned long long)counter, f_counter, (unsigned long)primes);

    if (!process_cancelled())
    {
        kernel_free(test);
    }

    return process_cancelled() ? EXIT_FAILURE : EXIT_SUCCESS;
}

const struct process app_thread = {
    .name = "thread",
    .help = "Runs nested threads for 20 seconds performing integer and floating-point counters (up to available slots)",
    .usage = "usage: thread [-n N]\n",
    .stack_size = 2048,
    .entry = main,
};
