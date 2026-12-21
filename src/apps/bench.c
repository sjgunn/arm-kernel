#include <string.h>

#include "apps.h"

#define BENCH_BATCH 1024
#define BENCH_POLL_MS 10

enum bench_phase
{
    BENCH_INTEGER,
    BENCH_FLOAT,
    BENCH_PRIMES,
    BENCH_PHASES
};

struct bench_result
{
    uint64_t operations;
    uint32_t elapsed_ms;
    uint32_t last;
    uint32_t last_prime;
    bool stopped;
};

static const char *const bench_names[] = {"integer", "float", "primes"};
static const uint32_t bench_durations[] = {3000, 3000, 5000};
static struct kernel_mutex bench_lock;
static uint32_t bench_owner;
static volatile uint32_t bench_integer_sink;
static volatile float bench_float_sink;

static __attribute__((noinline)) uint32_t bench_integer_batch(void)
{
    volatile uint32_t step = 1;
    uint32_t value = 0;
    for (unsigned i = 0; i < BENCH_BATCH; i++)
        value += step;
    return value;
}

static __attribute__((noinline)) float bench_float_batch(void)
{
    volatile float step = 1.0f;
    float value = 0.0f;
    for (unsigned i = 0; i < BENCH_BATCH; i++)
        value += step;
    return value;
}

static bool bench_prime(uint32_t n)
{
    if (n < 2)
        return false;
    if (n == 2)
        return true;
    if ((n & 1) == 0)
        return false;
    for (uint32_t divisor = 3; divisor <= n / divisor; divisor += 2)
    {
        if (n % divisor == 0)
            return false;
    }
    return true;
}

static uint32_t bench_elapsed(uint32_t start)
{
    return (uint32_t)(kernel_ticks() - start) * KERNEL_TICK_MS;
}

static bool bench_cancelled(struct app_context *context)
{
    int key;
    while ((key = app_getchar(context)) != -1)
    {
        if (key == 'q')
            return true;
    }
    return app_cancelled(context);
}

static bool bench_poll(struct app_context *context, uint32_t elapsed, uint32_t *last_poll)
{
    if (elapsed - *last_poll < BENCH_POLL_MS)
        return false;
    *last_poll = elapsed;
    return bench_cancelled(context);
}

static struct bench_result bench_count(struct app_context *context, enum bench_phase phase)
{
    struct bench_result result = {0};
    uint32_t start = kernel_ticks(), last_poll = 0;
    if (bench_cancelled(context))
    {
        result.stopped = true;
        return result;
    }

    for (;;)
    {
        result.elapsed_ms = bench_elapsed(start);
        if (result.elapsed_ms >= bench_durations[phase])
            break;
        if (bench_poll(context, result.elapsed_ms, &last_poll))
        {
            result.stopped = true;
            break;
        }
        if (phase == BENCH_INTEGER)
            bench_integer_sink = bench_integer_batch();
        else
            bench_float_sink = bench_float_batch();
        result.operations += BENCH_BATCH;
    }
    result.elapsed_ms = bench_elapsed(start);
    return result;
}

static struct bench_result bench_primes(struct app_context *context)
{
    struct bench_result result = {0};
    uint32_t start = kernel_ticks(), last_poll = 0, candidate = 2;
    if (bench_cancelled(context))
    {
        result.stopped = true;
        return result;
    }

    for (;;)
    {
        result.elapsed_ms = bench_elapsed(start);
        if (result.elapsed_ms >= bench_durations[BENCH_PRIMES])
            break;
        if (bench_poll(context, result.elapsed_ms, &last_poll))
        {
            result.stopped = true;
            break;
        }
        result.last = candidate;
        if (bench_prime(candidate))
        {
            result.operations++;
            result.last_prime = candidate;
        }
        if (candidate == UINT32_MAX)
            break;
        candidate += candidate == 2 ? 1 : 2;
    }
    result.elapsed_ms = bench_elapsed(start);
    return result;
}

static uint64_t bench_rate(const struct bench_result *result)
{
    return result->elapsed_ms ? result->operations * 1000 / result->elapsed_ms : 0;
}

static void bench_report(struct app_context *context, enum bench_phase phase, const struct bench_result *result)
{
    const char *name = bench_names[phase];
    uint64_t rate = bench_rate(result);
    if (phase == BENCH_PRIMES)
    {
        app_message(context, SEVERITY_NORMAL, "%s %lu.%03lu s: %llu primes, %llu/s; through %lu (last prime %lu)",
                    name, (unsigned long)(result->elapsed_ms / 1000), (unsigned long)(result->elapsed_ms % 1000),
                    (unsigned long long)result->operations, (unsigned long long)rate,
                    (unsigned long)result->last, (unsigned long)result->last_prime);
    }
    else
    {
        app_message(context, SEVERITY_NORMAL, "%s %lu.%03lu s: %llu ops, %llu ops/s",
                    name, (unsigned long)(result->elapsed_ms / 1000), (unsigned long)(result->elapsed_ms % 1000),
                    (unsigned long long)result->operations, (unsigned long long)rate);
    }
}

static void bench_app(struct app_context *context)
{
    enum bench_phase selected = BENCH_PHASES;
    if (context->argc > 2)
    {
        app_printf(context, "%s", app_bench.usage);
        return;
    }
    if (context->argc == 2)
    {
        for (unsigned i = 0; i < BENCH_PHASES; i++)
        {
            if (strcmp(context->argv[1], bench_names[i]) == 0)
                selected = (enum bench_phase)i;
        }
        if (selected == BENCH_PHASES)
        {
            app_printf(context, "%s", app_bench.usage);
            return;
        }
    }

    kernel_mutex_lock(&bench_lock);
    if (bench_owner && thread_exists(bench_owner))
    {
        kernel_mutex_unlock(&bench_lock);
        app_printf(context, "bench: already running\n");
        return;
    }
    bench_owner = thread_current_id();
    kernel_mutex_unlock(&bench_lock);

    if (selected == BENCH_PHASES)
        app_printf(context, "bench: integer 3 s, float 3 s, primes 5 s (single thread)\n");
    else
        app_printf(context, "bench: %s %lu s (single thread)\n", bench_names[selected],
                   (unsigned long)(bench_durations[selected] / 1000));

    for (unsigned i = 0; i < BENCH_PHASES; i++)
    {
        if (selected != BENCH_PHASES && selected != (enum bench_phase)i)
            continue;
        enum bench_phase phase = (enum bench_phase)i;
        struct bench_result result = phase == BENCH_PRIMES ? bench_primes(context) : bench_count(context, phase);
        if (result.stopped)
        {
            app_printf(context, "bench: stopped\n");
            break;
        }
        bench_report(context, phase, &result);
    }

    kernel_mutex_lock(&bench_lock);
    bench_owner = 0;
    kernel_mutex_unlock(&bench_lock);
}

const struct app app_bench = {
    .name = "bench",
    .help = "[integer|float|primes]: timed single-thread benchmarks",
    .usage = "usage: bench [integer|float|primes]\n  default: integer 3 s, float 3 s, primes 5 s; q stops\n",
    .stack_size = 1024,
    .entry = bench_app,
};
