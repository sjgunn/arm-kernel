#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define FLOAT_TEST
#define main float_main
#include "../src/apps/float.c"
#undef main

static struct thread fake_threads[FLOAT_WORKERS];
static thread_entry_t entries[FLOAT_WORKERS];
static void *arguments[FLOAT_WORKERS];
static unsigned created, max_workers = FLOAT_WORKERS;
static uint32_t current = 1;
static bool parent_alive = true, cancelled, logged, inject_failure;
static int key = -1;
static char output[4096];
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

uint32_t thread_current_id(void)
{
    return current;
}

bool thread_exists(uint32_t id)
{
    return id == 1 && parent_alive;
}

bool thread_cancelled(void)
{
    return cancelled;
}

bool process_cancelled(void)
{
    return cancelled;
}

int process_getchar(void)
{
    int result = key;
    key = -1;
    return result;
}

void thread_yield(void)
{
}

struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t size)
{
    assert(name && size == FLOAT_WORKER_STACK);
    if (created == max_workers)
    {
        return NULL;
    }

    struct thread *thread = &fake_threads[created];
    thread->id = 10 + created;
    entries[created] = entry;
    arguments[created] = arg;
    created++;
    return thread;
}

void thread_sleep(uint32_t ms)
{
    assert(ms == 10);
    for (unsigned i = 0; i < created; i++)
    {
        current = fake_threads[i].id;
        entries[i](arguments[i]);
    }

    current = 1;
    if (inject_failure && created == FLOAT_WORKERS)
    {
        struct float_worker *worker = &run.workers[0];
        worker->arithmetic_failed = 1;
        worker->register_failed = 2;
        worker->status_failed = 1;
        worker->mismatch = true;
        worker->first_register = 17;
        worker->expected = 0x11223344;
        worker->found = 0x55667788;
        worker->status_mismatch = true;
        worker->expected_status = 1;
        worker->found_status = 2;
    }
}

bool process_parse_int(const char *text, uint32_t *number)
{
    unsigned n = 0;
    if (!*text)
    {
        return false;
    }

    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        n = n * 10 + (unsigned)(*text - '0');
    }

    if (!n)
    {
        return false;
    }

    *number = n;
    return true;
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

void process_message(enum severity severity, const char *format, ...)
{
    (void)format;
    assert(severity == SEVERITY_ERROR);
    logged = true;
}

static void reset(void)
{
    memset(&run, 0, sizeof run);
    memset(fake_threads, 0, sizeof fake_threads);
    memset(entries, 0, sizeof entries);
    memset(arguments, 0, sizeof arguments);
    created = 0;
    max_workers = FLOAT_WORKERS;
    current = 1;
    parent_alive = true;
    cancelled = false;
    logged = false;
    inject_failure = false;
    key = -1;
    output[0] = '\0';
    output_size = 0;
}

int main(void)
{
    uint32_t expected[FLOAT_REGISTERS], found[FLOAT_REGISTERS];
    for (unsigned i = 0; i < FLOAT_REGISTERS; i++)
    {
        expected[i] = float_pattern(0, 1, i);
        found[i] = expected[i];
        assert(float_pattern(1, 1, i) != expected[i]);
        assert(float_pattern(0, 2, i) != expected[i]);
    }

    assert(float_register_mismatch(expected, found) == FLOAT_REGISTERS);
    found[17] ^= 1;
    assert(float_register_mismatch(expected, found) == 17);
    assert(float_status_matches(float_status(1), float_status(1) | 0x01000000));
    assert(!float_status_matches(float_status(1), float_status(2)));
    assert(!float_status_matches(float_status(1), float_status(1) ^ 2));
    assert(float_sums_wrong(1) == 0 && float_sums_wrong(2) == 0 && float_sums_wrong(3) == 0);

    char *no_args[] = {"float"};
    struct process_context context = {.argc = 1, .argv = no_args};
    reset();
    process_float.entry(context.argc, context.argv);
    assert(created == FLOAT_WORKERS && strstr(output, "PASS; 3 workers, 100 rounds"));
    assert(strstr(output, "arithmetic 60000/60000"));
    assert(!run.active && run.workers[0].done && run.workers[1].done && run.workers[2].done);

    char *args[] = {"float", "test", "2"};
    context = (struct process_context){.argc = 3, .argv = args};
    reset();
    process_float.entry(context.argc, context.argv);
    assert(strstr(output, "PASS; 3 workers, 2 rounds; arithmetic 1200/1200"));

    char *invalid[] = {"float", "0"};
    context = (struct process_context){.argc = 2, .argv = invalid};
    reset();
    process_float.entry(context.argc, context.argv);
    assert(!created && strstr(output, "usage: float"));

    char *large[] = {"float", "10001"};
    context = (struct process_context){.argc = 2, .argv = large};
    reset();
    process_float.entry(context.argc, context.argv);
    assert(!created && strstr(output, "usage: float"));

    reset();
    max_workers = 2;
    context = (struct process_context){.argc = 1, .argv = no_args};
    process_float.entry(context.argc, context.argv);
    assert(created == 2 && strstr(output, "need 3 free thread slots; started 2"));
    assert(!run.active && run.workers[0].done && run.workers[1].done);

    reset();
    max_workers = 0;
    process_float.entry(context.argc, context.argv);
    assert(!created && strstr(output, "started 0") && !run.active);

    reset();
    run.active = true;
    run.parent = 1;
    process_float.entry(context.argc, context.argv);
    assert(!created && strstr(output, "already running"));

    reset();
    cancelled = true;
    process_float.entry(context.argc, context.argv);
    assert(strstr(output, "STOPPED") && !run.active);

    reset();
    key = 'q';
    process_float.entry(context.argc, context.argv);
    assert(strstr(output, "STOPPED") && !run.active);

    reset();
    inject_failure = true;
    process_float.entry(context.argc, context.argv);
    assert(strstr(output, "FAIL") && strstr(output, "s17 expected 11223344 found 55667788"));
    assert(strstr(output, "FPSCR expected 00000001 found 00000002") && logged);

    puts("float tests passed");
    return 0;
}
