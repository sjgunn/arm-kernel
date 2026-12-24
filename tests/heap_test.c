#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define main heap_main
#include "../src/apps/heap.c"
#undef main

struct allocation
{
    size_t size;
};

static uint32_t now;
static uint32_t baseline = 4096;
static uint32_t heap_size = 65536;
static uint32_t held;
static size_t allocation_limit = 65536;
static bool cancelled;
static uint32_t cancel_at;
static bool parent_alive = true;
static unsigned allocations;
static unsigned frees;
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

bool process_exists(uint32_t id)
{
    return id == 1 && parent_alive;
}

uint32_t thread_current_id(void)
{
    return 1;
}

uint32_t kernel_ticks(void)
{
    return now;
}

bool process_cancelled(void)
{
    return cancelled;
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

void kernel_heap_info(struct heap_info *info)
{
    *info = (struct heap_info){.size = heap_size, .used = baseline + held};
}

void *kernel_malloc(size_t size)
{
    if (size > allocation_limit)
    {
        return NULL;
    }

    struct allocation *a = malloc(sizeof *a + size);
    assert(a);
    a->size = size;
    held += size;
    allocations++;
    return a + 1;
}

void kernel_free(void *memory)
{
    struct allocation *a = (struct allocation *)memory - 1;
    assert(held >= a->size);
    held -= a->size;
    frees++;
    free(a);
}

void thread_sleep(uint32_t ms)
{
    now += ms / KERNEL_TICK_MS;
    if (cancel_at && now >= cancel_at)
    {
        cancelled = true;
    }
}

static void reset(void)
{
    memset(&test_lock, 0, sizeof test_lock);
    owner = 0;
    now = 0;
    held = 0;
    baseline = 4096;
    heap_size = 65536;
    allocation_limit = 65536;
    cancelled = false;
    cancel_at = 0;
    parent_alive = true;
    allocations = 0;
    frees = 0;
    output[0] = '\0';
    output_size = 0;
}

int main(void)
{
    char *args[] = {"heap", "test"};
    struct process_context context = {.argc = 2, .argv = args};
    reset();
    assert(available(&(struct heap_info){.size = 65536, .used = 4096}) == 45056);
    assert(available(&(struct heap_info){.size = 65536, .used = 65536}) == 0);
    assert(available(&(struct heap_info){.size = 65536, .used = 50000}) == 0);
    process_heap.entry(context.argc, context.argv);
    assert(now == HEAP_TEST_DURATION_MS);
    assert(allocations == frees && allocations > 1);
    assert(held == 0 && owner == 0);
    assert(strstr(output, "target 45056 bytes") && strstr(output, "held 45056 bytes, freed 45056 bytes"));

    reset();
    cancel_at = 5000;
    process_heap.entry(context.argc, context.argv);
    assert(now >= 5000 && now < HEAP_TEST_DURATION_MS);
    assert(allocations == frees && held == 0 && owner == 0);
    assert(strstr(output, "heap test stopped"));

    reset();
    allocation_limit = 1024;
    process_heap.entry(context.argc, context.argv);
    assert(held == 0 && allocations == frees);
    assert(strstr(output, "held 45056 bytes, freed 45056 bytes"));

    reset();
    baseline = heap_size - HEAP_TEST_RESERVE;
    process_heap.entry(context.argc, context.argv);
    assert(allocations == 0 && frees == 0 && held == 0);
    assert(strstr(output, "target 0 bytes") && strstr(output, "held 0 bytes, freed 0 bytes"));

    reset();
    owner = 1;
    process_heap.entry(context.argc, context.argv);
    assert(strstr(output, "already running") && allocations == 0);
    parent_alive = false;
    process_heap.entry(context.argc, context.argv);
    assert(allocations == frees && held == 0);

    puts("heap test passed");
    return 0;
}
