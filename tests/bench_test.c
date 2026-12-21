#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/apps/bench.c"

static uint32_t now;
static bool cancelled, parent_alive = true, logged;
static uint32_t quit_after;
static char output[4096], messages[4096];
static size_t output_size, messages_size;

uint32_t kernel_ticks(void) { now += 10; return now; }
uint32_t thread_current_id(void) { return 1; }
bool thread_exists(uint32_t id) { return id == 1 && parent_alive; }
bool app_cancelled(struct app_context *context) { (void)context; return cancelled; }
int app_getchar(struct app_context *context)
{
    (void)context;
    if (quit_after && now >= quit_after)
    {
        quit_after = 0;
        return 'q';
    }
    return -1;
}

void kernel_mutex_lock(struct kernel_mutex *mutex) { assert(!mutex->owner); mutex->owner = (struct thread *)1; }
void kernel_mutex_unlock(struct kernel_mutex *mutex) { assert(mutex->owner); mutex->owner = NULL; }

void app_printf(struct app_context *context, const char *format, ...)
{
    (void)context;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output + output_size, sizeof output - output_size, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof output - output_size);
    output_size += (size_t)n;
}

void app_message(struct app_context *context, enum severity severity, const char *format, ...)
{
    (void)context;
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
    cancelled = false;
    parent_alive = true;
    logged = false;
    quit_after = 0;
    bench_owner = 0;
    output[0] = '\0';
    messages[0] = '\0';
    output_size = messages_size = 0;
}

int main(void)
{
    assert(BENCH_PHASES == 3 && bench_durations[BENCH_INTEGER] == 3000 &&
           bench_durations[BENCH_FLOAT] == 3000 && bench_durations[BENCH_PRIMES] == 5000);
    assert(bench_integer_batch() == BENCH_BATCH && bench_float_batch() == (float)BENCH_BATCH);
    assert(!bench_prime(0) && !bench_prime(1) && bench_prime(2) && bench_prime(3));
    assert(!bench_prime(4) && bench_prime(5) && !bench_prime(9) && bench_prime(97));
    assert(!bench_prime(121) && !bench_prime(65535) && bench_prime(65537));
    assert(bench_prime(2147483647u) && bench_prime(4294967291u));
    assert(bench_rate(&(struct bench_result){.operations = 3000, .elapsed_ms = 3000}) == 1000);
    assert(bench_rate(&(struct bench_result){.operations = 3000, .elapsed_ms = 0}) == 0);

    char *all[] = {"bench"};
    struct app_context context = {.argc = 1, .argv = all};
    reset();
    app_bench.entry(&context);
    assert(strstr(output, "bench: integer 3.0") && strstr(output, "bench: float 3.0") &&
           strstr(output, "bench: primes 5.0"));
    assert(strstr(output, "ops/s") && strstr(output, "primes,") && strstr(output, "last prime"));
    assert(strstr(messages, "integer") && strstr(messages, "float") && strstr(messages, "primes") && logged);
    assert(!bench_owner);

    char *integer[] = {"bench", "integer"};
    context = (struct app_context){.argc = 2, .argv = integer};
    reset();
    app_bench.entry(&context);
    assert(strstr(output, "bench: integer 3.0") && !strstr(output, "bench: float"));
    assert(bench_integer_sink == BENCH_BATCH && !bench_owner);

    char *floating[] = {"bench", "float"};
    context = (struct app_context){.argc = 2, .argv = floating};
    reset();
    app_bench.entry(&context);
    assert(strstr(output, "bench: float 3.0") && !strstr(output, "bench: integer"));
    assert(bench_float_sink == (float)BENCH_BATCH);

    char *primes[] = {"bench", "primes"};
    context = (struct app_context){.argc = 2, .argv = primes};
    reset();
    struct bench_result prime = bench_primes(&context);
    assert(prime.last >= 3 && prime.last_prime >= 3 && prime.operations > 2 && !prime.stopped);
    uint64_t count = 0;
    for (uint32_t n = 2; n <= prime.last; n++)
        if (bench_prime(n)) count++;
    assert(count == prime.operations && bench_prime(prime.last_prime));
    reset();
    app_bench.entry(&context);
    assert(strstr(output, "bench: primes 5.0") && !strstr(output, "bench: float"));

    char *invalid[] = {"bench", "nope"};
    context = (struct app_context){.argc = 2, .argv = invalid};
    reset();
    app_bench.entry(&context);
    assert(strstr(output, "usage: bench") && !logged);

    context = (struct app_context){.argc = 1, .argv = all};
    reset();
    bench_owner = 1;
    app_bench.entry(&context);
    assert(strstr(output, "already running") && !logged);

    reset();
    quit_after = 1500;
    app_bench.entry(&context);
    assert(strstr(output, "bench: stopped") && !strstr(output, "bench: float") && !logged && !bench_owner);

    reset();
    cancelled = true;
    app_bench.entry(&context);
    assert(strstr(output, "bench: stopped") && !logged && !bench_owner);

    puts("bench tests passed");
    return 0;
}
