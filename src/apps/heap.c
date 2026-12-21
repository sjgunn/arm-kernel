#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "../kernel.h"

#define HEAP_TEST_DURATION_MS 20000
#define HEAP_TEST_STEP_MS 100
#define HEAP_TEST_CHUNK 2048
#define HEAP_TEST_RESERVE 16384

struct heap_chunk
{
    struct heap_chunk *next;
    size_t size;
};

static struct kernel_mutex test_lock;
static uint32_t owner;

static uint32_t available(const struct heap_info *heap)
{
    if (heap->size <= heap->used || heap->size - heap->used <= HEAP_TEST_RESERVE)
        return 0;
    return heap->size - heap->used - HEAP_TEST_RESERVE;
}

static struct heap_chunk *allocate(size_t size, struct heap_chunk *head)
{
    struct heap_chunk *chunk = kernel_malloc(size);
    if (!chunk)
        return NULL;
    chunk->next = head;
    chunk->size = size;
    memset(chunk + 1, 0xa5, size - sizeof *chunk);
    return chunk;
}

static struct heap_chunk *allocate_best(size_t size, struct heap_chunk *head, size_t *allocated)
{
    while (size > sizeof(struct heap_chunk))
    {
        struct heap_chunk *chunk = allocate(size, head);
        if (chunk)
        {
            *allocated = size;
            return chunk;
        }
        if (size <= 256)
            break;
        size /= 2;
        if (size < 256)
            size = 256;
    }
    return NULL;
}

static size_t release(struct heap_chunk *head)
{
    size_t freed = 0;
    while (head)
    {
        struct heap_chunk *next = head->next;
        freed += head->size;
        kernel_free(head);
        head = next;
    }
    return freed;
}

static void heap_test(struct app_context *context)
{
    kernel_mutex_lock(&test_lock);
    if (owner && thread_exists(owner))
    {
        kernel_mutex_unlock(&test_lock);
        app_printf(context, "heap test already running\n");
        return;
    }

    owner = thread_current_id();
    kernel_mutex_unlock(&test_lock);

    struct heap_info heap;
    kernel_heap_info(&heap);
    uint32_t target = available(&heap);
    uint32_t start = kernel_ticks();
    uint32_t held = 0;
    struct heap_chunk *head = NULL;
    app_printf(context, "heap test: target %lu bytes, reserving %lu bytes\n", (unsigned long)target, (unsigned long)HEAP_TEST_RESERVE);

    for (;;)
    {
        uint32_t elapsed = (uint32_t)(kernel_ticks() - start) * KERNEL_TICK_MS;
        if (elapsed >= HEAP_TEST_DURATION_MS)
            break;
        if (app_cancelled(context))
            break;
        if (held < target)
        {
            kernel_heap_info(&heap);
            uint32_t room = available(&heap);
            uint32_t desired = (uint32_t)((uint64_t)target * elapsed / HEAP_TEST_DURATION_MS);
            if (desired > held && desired - held >= HEAP_TEST_CHUNK && room > 0)
            {
                size_t size = desired - held;
                if (size > HEAP_TEST_CHUNK)
                    size = HEAP_TEST_CHUNK;
                if (size > room)
                    size = room;
                size_t allocated;
                struct heap_chunk *chunk = allocate_best(size, head, &allocated);
                if (chunk)
                {
                    head = chunk;
                    held += allocated;
                    app_printf(context, "Allocated %lu bytes, held %lu bytes\n", (unsigned long)allocated, (unsigned long)held);
                }
            }
        }

        thread_sleep(HEAP_TEST_STEP_MS);
    }

    // Try to reach the target at the deadline, too, in case earlier attempts
    // failed because of fragmentation or another thread briefly using memory.
    while (!app_cancelled(context) && held < target)
    {
        kernel_heap_info(&heap);
        uint32_t room = available(&heap);
        size_t size = target - held;
        if (size > HEAP_TEST_CHUNK)
            size = HEAP_TEST_CHUNK;
        if (size > room)
            size = room;
        size_t allocated;
        struct heap_chunk *chunk = allocate_best(size, head, &allocated);
        if (chunk)
        {
            head = chunk;
            held += allocated;
        }
        else
            break;
    }
    size_t freed = release(head);
    kernel_mutex_lock(&test_lock);
    owner = 0;
    kernel_mutex_unlock(&test_lock);
    app_printf(context, "heap test %s: held %lu bytes, freed %lu bytes\n",
               app_cancelled(context) ? "stopped" : "done", (unsigned long)held, (unsigned long)freed);
}

static void heap_app(struct app_context *context)
{
    heap_test(context);
}

const struct app app_heap = {
    .name = "heap",
    .help = "test: progressively consume heap for 20 s, then free it",
    .usage = "usage: heap [test]\n  heap: show stats; heap test: 20 s, reserves 16 KiB\n",
    .stack_size = 1024,
    .entry = heap_app,
};
