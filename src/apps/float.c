#include <stdio.h>
#include <string.h>

#include "apps.h"

#define FLOAT_WORKERS 3
#define FLOAT_ROUNDS 100
#define FLOAT_MAX_ROUNDS 10000
#define FLOAT_SUMS 200
#define FLOAT_REGISTERS 32
#define FLOAT_FPSCR_MASK 0x00c0001fu // rounding mode and the five exception flags
#define FLOAT_WORKER_STACK 1024

#if defined(__ARM_FP) && (__ARM_FP & 4)
#define FLOAT_HAS_FPU 1
void float_registers_capture(const uint32_t *input, uint32_t *output, uint32_t status, uint32_t *found_status);
#else
#define FLOAT_HAS_FPU 0
#endif

struct float_worker
{
    const char *name;
    unsigned index;
    bool done;
    uint32_t rounds;
    uint32_t arithmetic_failed;
    uint32_t register_failed;
    uint32_t status_failed;
    bool mismatch;
    unsigned first_register;
    uint32_t expected;
    uint32_t found;
    bool status_mismatch;
    uint32_t expected_status;
    uint32_t found_status;
};

struct float_run
{
    struct kernel_mutex lock;
    bool active;
    bool ready;
    bool stop;
    uint32_t parent;
    uint32_t rounds;
    unsigned count;
    struct float_worker workers[FLOAT_WORKERS];
};

static struct float_run run;

#if FLOAT_HAS_FPU || defined(FLOAT_TEST)
static uint32_t float_pattern(unsigned worker, uint32_t round, unsigned reg)
{
    return ((reg & 1) ? 0x80000000u : 0) | 0x3f000000u | ((worker + 1) << 16) |
           ((round & 0xffu) << 8) | reg;
}

static uint32_t float_status(unsigned worker)
{
    return ((uint32_t)worker << 22) | (1u << worker);
}

static bool float_status_matches(uint32_t expected, uint32_t found)
{
    return (expected & FLOAT_FPSCR_MASK) == (found & FLOAT_FPSCR_MASK);
}

static unsigned float_register_mismatch(const uint32_t *expected, const uint32_t *found)
{
    for (unsigned i = 0; i < FLOAT_REGISTERS; i++)
    {
        if (expected[i] != found[i])
            return i;
    }
    return FLOAT_REGISTERS;
}
#endif

static void float_check_registers(struct float_worker *worker, uint32_t round)
{
#if FLOAT_HAS_FPU
    uint32_t expected[FLOAT_REGISTERS], found[FLOAT_REGISTERS];
    uint32_t status = float_status(worker->index), found_status;
    for (unsigned i = 0; i < FLOAT_REGISTERS; i++)
        expected[i] = float_pattern(worker->index, round, i);

    float_registers_capture(expected, found, status, &found_status);
    unsigned first = float_register_mismatch(expected, found);
    if (first < FLOAT_REGISTERS && !worker->mismatch)
    {
        worker->mismatch = true;
        worker->first_register = first;
        worker->expected = expected[first];
        worker->found = found[first];
    }
    for (unsigned i = 0; i < FLOAT_REGISTERS; i++)
    {
        if (expected[i] != found[i])
            worker->register_failed++;
    }
    if (!float_status_matches(status, found_status))
    {
        if (!worker->status_mismatch)
        {
            worker->status_mismatch = true;
            worker->expected_status = status;
            worker->found_status = found_status;
        }
        worker->status_failed++;
    }
#else
    (void)worker;
    (void)round;
#endif
}

static __attribute__((noinline)) uint32_t float_sums_wrong(unsigned factor)
{
    uint32_t wrong = 0;
    for (unsigned repeat = 0; repeat < FLOAT_SUMS; repeat++)
    {
        volatile float sum = 0.0f;
        for (unsigned i = 1; i <= 1000; i++)
            sum += (float)(i + repeat) * (float)factor;
        if (sum != (float)((500500u + 1000u * repeat) * factor))
            wrong++;
    }
    return wrong;
}

static bool float_workers_done_locked(void)
{
    for (unsigned i = 0; i < run.count; i++)
    {
        if (!run.workers[i].done)
            return false;
    }
    return true;
}

static bool float_worker_stop(void)
{
    kernel_mutex_lock(&run.lock);
    bool stop = run.stop || !thread_exists(run.parent);
    kernel_mutex_unlock(&run.lock);
    return stop || thread_cancelled();
}

static void float_worker(void *arg)
{
    struct float_worker *worker = arg;
    for (;;)
    {
        kernel_mutex_lock(&run.lock);
        bool ready = run.ready;
        kernel_mutex_unlock(&run.lock);
        if (ready || float_worker_stop())
            break;
        thread_yield();
    }

    for (uint32_t round = 0; round < run.rounds && !float_worker_stop(); round++)
    {
        float_check_registers(worker, round);
        worker->arithmetic_failed += float_sums_wrong(worker->index + 1);
        worker->rounds++;
        thread_yield();
    }

    kernel_mutex_lock(&run.lock);
    worker->done = true;
    kernel_mutex_unlock(&run.lock);
}

static void float_app(struct app_context *context)
{
    int arg = 1;
    uint32_t rounds = FLOAT_ROUNDS;
    if (arg < context->argc && strcmp(context->argv[arg], "test") == 0)
        arg++;
    if (arg < context->argc && (!app_parse_int(context->argv[arg], &rounds) || rounds > FLOAT_MAX_ROUNDS))
    {
        app_printf(context, "%s", app_float.usage);
        return;
    }
    if (arg < context->argc)
        arg++;
    if (arg != context->argc)
    {
        app_printf(context, "%s", app_float.usage);
        return;
    }

    kernel_mutex_lock(&run.lock);
    if (run.active && (thread_exists(run.parent) || !float_workers_done_locked()))
    {
        kernel_mutex_unlock(&run.lock);
        app_printf(context, "float: already running\n");
        return;
    }
    run.active = true;
    run.ready = false;
    run.stop = false;
    run.parent = thread_current_id();
    run.rounds = rounds;
    run.count = 0;
    memset(run.workers, 0, sizeof run.workers);
    kernel_mutex_unlock(&run.lock);

    static const char *const names[] = {"float0", "float1", "float2"};
    for (unsigned i = 0; i < FLOAT_WORKERS; i++)
    {
        struct float_worker *worker = &run.workers[i];
        worker->name = names[i];
        worker->index = i;
        if (!thread_create_sized(worker->name, float_worker, worker, FLOAT_WORKER_STACK))
            break;
        kernel_mutex_lock(&run.lock);
        run.count++;
        kernel_mutex_unlock(&run.lock);
    }

    kernel_mutex_lock(&run.lock);
    bool insufficient = run.count < FLOAT_WORKERS;
    if (run.count < FLOAT_WORKERS)
        run.stop = true;
    unsigned started = run.count;
    run.ready = true;
    kernel_mutex_unlock(&run.lock);
    if (insufficient)
        app_printf(context, "float: need %u free thread slots; started %u\n", FLOAT_WORKERS, started);

    for (;;)
    {
        bool quit = false;
        int key;
        while ((key = app_getchar(context)) != -1)
        {
            if (key == 'q')
                quit = true;
        }
        kernel_mutex_lock(&run.lock);
        if (quit || app_cancelled(context))
            run.stop = true;
        bool done = float_workers_done_locked();
        kernel_mutex_unlock(&run.lock);
        if (done)
            break;
        thread_sleep(10);
    }

    kernel_mutex_lock(&run.lock);
    uint32_t completed = 0, arithmetic_failed = 0, register_failed = 0, status_failed = 0;
    for (unsigned i = 0; i < run.count; i++)
    {
        struct float_worker *worker = &run.workers[i];
        completed += worker->rounds;
        arithmetic_failed += worker->arithmetic_failed;
        register_failed += worker->register_failed;
        status_failed += worker->status_failed;
    }
    bool failed = arithmetic_failed || register_failed || status_failed;
    bool complete = run.count == FLOAT_WORKERS && completed == rounds * FLOAT_WORKERS;
    bool stopped = run.stop || !complete;
    uint32_t arithmetic_checks = completed * FLOAT_SUMS;
#if FLOAT_HAS_FPU
    uint32_t register_checks = FLOAT_HAS_FPU ? completed * FLOAT_REGISTERS : 0;
    uint32_t status_checks = FLOAT_HAS_FPU ? completed : 0;
#endif
    kernel_mutex_unlock(&run.lock);
    if (run.count == FLOAT_WORKERS)
    {
        app_printf(context, "float: %s; %u workers, %lu rounds; arithmetic %lu/%lu",
                   failed ? "FAIL" : stopped ? "STOPPED" : "PASS", run.count,
                   (unsigned long)rounds, (unsigned long)(arithmetic_checks - arithmetic_failed), (unsigned long)arithmetic_checks);
#if FLOAT_HAS_FPU
        app_printf(context, "; registers %lu/%lu; FPSCR %lu/%lu",
                   (unsigned long)(register_checks - register_failed), (unsigned long)register_checks,
                   (unsigned long)(status_checks - status_failed), (unsigned long)status_checks);
#else
        app_printf(context, "; hardware FPU absent (arithmetic only)");
#endif
        app_printf(context, "\n");
    }
    if (failed)
    {
        for (unsigned i = 0; i < run.count; i++)
        {
            struct float_worker *worker = &run.workers[i];
            if (worker->mismatch)
                app_printf(context, "float: %s s%u expected %08lx found %08lx\n", worker->name,
                           worker->first_register, (unsigned long)worker->expected, (unsigned long)worker->found);
            if (worker->status_mismatch)
                app_printf(context, "float: %s FPSCR expected %08lx found %08lx\n", worker->name,
                           (unsigned long)worker->expected_status, (unsigned long)worker->found_status);
        }
        app_message(context, SEVERITY_ERROR, "float: FAIL; arithmetic %lu, registers %lu, FPSCR %lu",
                    (unsigned long)arithmetic_failed, (unsigned long)register_failed, (unsigned long)status_failed);
    }
    kernel_mutex_lock(&run.lock);
    run.active = false;
    kernel_mutex_unlock(&run.lock);
}

const struct app app_float = {
    .name = "float",
    .help = "[rounds]: test floating-point context switching",
    .usage = "usage: float [test] [rounds 1-10000]\n  default: 100 rounds; 3 workers; RP2350 checks s0-s31 and FPSCR\n",
    .stack_size = 1024,
    .entry = float_app,
};
