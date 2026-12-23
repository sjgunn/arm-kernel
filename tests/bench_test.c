#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main bench_main
#include "../src/apps/bench.c"
#undef main

static uint32_t now;
static unsigned tick_calls;
static bool cancelled, logged;
static uint32_t quit_after;
static char output[4096], messages[4096];
static size_t output_size, messages_size;

uint32_t kernel_ticks(void)
{
    tick_calls++;
    now += 10;
    return now;
}

bool process_cancelled(void)
{
    return cancelled;
}

int process_getchar(void)
{
    if (quit_after && now >= quit_after)
    {
        quit_after = 0;
        return 'q';
    }

    return -1;
}

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output + output_size, sizeof output - output_size, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof output - output_size);
    output_size += (size_t)n;
}

void process_print(const char *text)
{
    process_printf("%s", text);
}

void process_message(enum severity severity, const char *format, ...)
{
    assert(severity == SEVERITY_NORMAL);
    va_list args;
    va_start(args, format);
    int n = vsnprintf(messages + messages_size, sizeof messages - messages_size, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof messages - messages_size);
    messages_size += (size_t)n;
    logged = true;
}

static void reset(void)
{
    now = 0;
    tick_calls = 0;
    cancelled = false;
    logged = false;
    quit_after = 0;
    output[0] = '\0';
    messages[0] = '\0';
    output_size = messages_size = 0;
}

int main(void)
{
    assert(BENCH_PHASES == 3 && bench_durations[BENCH_INTEGER] == 3000 &&
           bench_durations[BENCH_FLOAT] == 3000 && bench_durations[BENCH_PRIMES] == 5000);
    assert(app_bench.stack_size == 1024);
    assert(bench_integer_batch() == BENCH_BATCH && bench_float_batch() == (float)BENCH_BATCH);
    assert(!bench_prime(0) && !bench_prime(1) && bench_prime(2) && bench_prime(3));
    assert(!bench_prime(4) && bench_prime(5) && !bench_prime(9) && bench_prime(97));
    assert(!bench_prime(121) && !bench_prime(65535) && bench_prime(65537));
    assert(bench_prime(2147483647u) && bench_prime(4294967291u));
    assert(bench_rate(&(struct bench_result){.operations = 3000, .elapsed_ms = 3000}) == 1000);
    assert(bench_rate(&(struct bench_result){.operations = 3000, .elapsed_ms = 0}) == 0);

    char *all[] = {"bench"};
    struct process_context context = {.argc = 1, .argv = all};
    reset();
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: integer 3 s, float 3 s, primes 5 s"));
    assert(strstr(output, "integer 3.010 s") && strstr(output, "float 3.010 s") &&
           strstr(output, "primes 5.010 s"));
    assert(strstr(output, "ops/s") && strstr(output, "primes,") && strstr(output, "last prime"));
    assert(strstr(messages, "integer") && strstr(messages, "float") && strstr(messages, "primes") && logged);

    char *integer[] = {"bench", "integer"};
    context = (struct process_context){.argc = 2, .argv = integer};
    reset();
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: integer 3 s") && !strstr(output, "bench: float"));

    char *floating[] = {"bench", "float"};
    context = (struct process_context){.argc = 2, .argv = floating};
    reset();
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: float 3 s") && !strstr(output, "bench: integer"));

    char *primes[] = {"bench", "primes"};
    context = (struct process_context){.argc = 2, .argv = primes};
    reset();
    struct bench_result prime = bench_primes();
    assert(prime.last >= 3 && prime.last_prime >= 3 && prime.operations > 2 && !prime.stopped);
    assert(tick_calls < prime.last / 2);
    uint64_t count = 0;
    for (uint32_t n = 2; n <= prime.last; n++)
    {
        if (bench_prime(n))
        {
            count++;
        }
    }

    assert(count == prime.operations && bench_prime(prime.last_prime));
    reset();
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: primes 5 s") && !strstr(output, "bench: float"));

    char *invalid[] = {"bench", "nope"};
    context = (struct process_context){.argc = 2, .argv = invalid};
    reset();
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "usage: bench") && !logged);

    context = (struct process_context){.argc = 1, .argv = all};
    reset();
    quit_after = 1500;
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: stopped") && !strstr(output, "bench: float") && !logged);

    reset();
    cancelled = true;
    app_bench.entry(context.argc, context.argv);
    assert(strstr(output, "bench: stopped") && !logged);

    puts("bench tests passed");
    return 0;
}
