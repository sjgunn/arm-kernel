#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool fail_arena;
static unsigned arena_allocations, arena_frees;

static void *test_arena_malloc(size_t size)
{
    if (fail_arena)
    {
        return NULL;
    }

    arena_allocations++;
    return malloc(size);
}

static void test_arena_free(void *memory)
{
    if (memory)
    {
        arena_frees++;
    }

    free(memory);
}

#define malloc test_arena_malloc
#define free test_arena_free
#include "../src/kernel.c"
#undef malloc
#undef free

bool arch_spi_dma_open(unsigned bus)
{
    (void)bus;
    return false;
}

bool arch_spi_dma_start(unsigned bus, const uint16_t *data, size_t pixels)
{
    (void)bus;
    (void)data;
    (void)pixels;
    return false;
}

void arch_spi_dma_close(unsigned bus)
{
    (void)bus;
}

static unsigned switches;
static bool checking_fault_order;
static bool privileged = true;
static uintptr_t mapped_stack, mapped_heap;
static size_t mapped_stack_size, mapped_heap_size;

void *arch_init_stack(void *top, void (*entry)(void *), void *arg)
{
    (void)entry;
    (void)arg;
    return (uint8_t *)top - 84;
}

bool arch_sp_is_below(const void *sp, const void *limit)
{
    return sp < limit;
}

void arch_pend_switch(void)
{
    switches++;
}

void arch_start(void)
{
    abort();
}

unsigned arch_core(void)
{
    return 0;
}

uint32_t arch_heap_size(void)
{
    return 0;
}

void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used)
{
    *size = 2048;
    *used = core == arch_core() ? 128 : 0;
}

void arch_cpu_info(struct cpu_info *info)
{
    (void)info;
}

uint32_t arch_micros(void)
{
    return 0;
}

void arch_idle(void)
{
}

void arch_wake_cores(void)
{
}

bool arch_privileged(void)
{
    return privileged;
}

void arch_set_privilege(bool privileged)
{
    (void)privileged;
}

void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size)
{
    mapped_stack = stack;
    mapped_stack_size = stack_size;
    mapped_heap = heap;
    mapped_heap_size = heap_size;
}

bool arch_flash_contains(uintptr_t address, size_t size)
{
    (void)address;
    (void)size;
    return true;
}

void arch_usbboot(void)
{
    abort();
}

uint32_t arch_pio_open(const struct kernel_pio_config *config)
{
    (void)config;
    return 0;
}

bool arch_pio_read(uint32_t handle, uint32_t *value)
{
    (void)handle;
    (void)value;
    return false;
}

bool arch_pio_close(uint32_t handle)
{
    (void)handle;
    return false;
}

uint32_t arch_spi_init(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

bool arch_spi_deinit(unsigned bus)
{
    (void)bus;
    return false;
}

uint32_t arch_spi_set_baudrate(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

uint32_t arch_spi_get_baudrate(unsigned bus)
{
    (void)bus;
    return 0;
}

uint32_t arch_i2c_init(unsigned bus, uint32_t baudrate)
{
    (void)bus;
    (void)baudrate;
    return 0;
}

bool arch_gpio_irq_open(unsigned pin, uint32_t events)
{
    (void)pin;
    (void)events;
    return false;
}

void arch_gpio_irq_close(unsigned pin, uint32_t events)
{
    (void)pin;
    (void)events;
}

int32_t arch_alarm_schedule(uint32_t period, uint32_t token)
{
    (void)period;
    (void)token;
    return 1;
}

void arch_alarm_cancel(int32_t id)
{
    (void)id;
}

uintptr_t arch_syscall(enum kernel_syscall n, uintptr_t a, uintptr_t b, uintptr_t c)
{
    (void)n;
    (void)a;
    (void)b;
    (void)c;
    abort();
}

uint32_t arch_lock(void)
{
    if (checking_fault_order && console_head != console_tail)
    {
        assert(threads[1].state != PROCESS_UNUSED);
    }

    return 0;
}

void arch_unlock(uint32_t previous)
{
    (void)previous;
}

uint32_t arch_heap_lock(void)
{
    return 0;
}

void arch_heap_unlock(uint32_t previous)
{
    (void)previous;
}

static void entry(void *arg)
{
    (void)arg;
}

static struct thread *thread_by_id(uint32_t id)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (threads[i].id == id)
        {
            return &threads[i];
        }
    }

    return NULL;
}

int main(void)
{
    size_t shared_size = 0;
    void *shared = kernel_shared_memory(&shared_size);
    assert(shared && shared_size == KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE && (uintptr_t)shared % 32 == 0);
    assert(!kernel_malloc(1));
    struct heap_info heap;
    kernel_heap_info(&heap);
    assert(heap.arena_bytes == 0 && arena_allocations == 0);

    uint32_t first = process_create_with_heap("first", entry, NULL, 256, 128);
    uint32_t second = process_create_sized("second", entry, NULL, 256);
    assert(first && second && first != second);
    struct thread *a = &threads[0], *b = &threads[1];
    assert(a->arena && b->arena && a->arena != b->arena);
    assert(a->arena_allocation && b->arena_allocation && arena_allocations == 2);
    assert((uintptr_t)a->arena % 32 == 0 && (uintptr_t)b->arena % 32 == 0);
    assert((uintptr_t)a->arena - (uintptr_t)a->arena_allocation >= KERNEL_ARENA_GUARD);
    assert((uintptr_t)b->arena - (uintptr_t)b->arena_allocation >= KERNEL_ARENA_GUARD);
    kernel_heap_info(&heap);
    assert(heap.arena_bytes == 2 * KERNEL_ARENA_SIZE);
    assert((uintptr_t)a->stack_limit == (uintptr_t)a->arena + KERNEL_ARENA_GUARD);
    assert((uintptr_t)a->heap_start == (uintptr_t)a->stack_limit + a->stack_size);
    assert(a->heap_size == 128 && b->heap_size == KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD - b->stack_size);
    assert(!process_writable(a, (uintptr_t)b->heap_start, 1));
    assert(!process_writable(a, (uintptr_t)a->arena, 1));
    assert(process_writable(a, (uintptr_t)a->heap_start, 1));
    assert(process_writable(a, (uintptr_t)shared, shared_size));

    kernel_current[0] = a;
    a->on_core = true;
    void *p = kernel_malloc(64), *q = kernel_malloc(64);
    assert(p && q && p != q && (uintptr_t)p % 8 == 0 && (uintptr_t)q % 8 == 0);
    assert(!kernel_malloc(1) && a->heap_bytes == 128);
    kernel_free(p);
    assert(a->heap_bytes == 64);
    assert(kernel_malloc(64) == p);
    kernel_free(p);
    kernel_free(q);
    assert(a->heap_bytes == 0);
    assert(kernel_malloc(128) == p);
    kernel_free(p);
    assert(a->heap_bytes == 0);

    void *foreign = kernel_malloc(8);
    kernel_current[0] = b;
    kernel_free(foreign);
    assert(a->heap_bytes == 8);
    kernel_current[0] = a;
    kernel_free(foreign);
    assert(a->heap_bytes == 0);

    kernel_current[0] = NULL;
    a->on_core = false;
    assert(kernel_pick_next() == a);
    assert(mapped_stack == (uintptr_t)a->stack_limit && mapped_stack_size == a->stack_size);
    assert(mapped_heap == (uintptr_t)a->heap_start && mapped_heap_size == a->heap_size);
    kernel_current[0] = NULL;
    a->on_core = false;

    assert(process_kill(first));
    kernel_heap_info(&heap);
    assert(!a->arena_owned && !a->stack_limit && !a->heap_start);
    assert(!a->arena_allocation && arena_frees == 1 && heap.arena_bytes == KERNEL_ARENA_SIZE);
    assert(heap.stacks == b->stack_size && heap.used == b->stack_size);
    uint32_t replacement = process_create_sized("replacement", entry, NULL, 256);
    assert(replacement && replacement != first && a->arena_owned);

    kernel_current[0] = b;
    void *blocks[KERNEL_MAX_HEAP_BLOCKS];
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        blocks[i] = kernel_malloc(8);
        assert(blocks[i]);
    }

    assert(!kernel_malloc(8));
    for (unsigned i = 0; i < KERNEL_MAX_HEAP_BLOCKS; i++)
    {
        kernel_free(blocks[i]);
    }

    assert(b->heap_bytes == 0);
    struct kernel_mutex held = {0};
    kernel_mutex_lock(&held);
    assert(held.owner == b);
    uint64_t fault_position = dmesg_end;
    kernel_set_foreground_process(second);
    privileged = false;
    kernel_set_foreground_process(first);
    assert(foreground_process_id == second);
    privileged = true;
    checking_fault_order = true;
    size_t fault_tail = console_tail;
    assert(kernel_process_fault_details(0x82, 0x20050000, 0x10001234, 1));
    checking_fault_order = false;
    assert(!held.owner);
    struct message_info fault;
    assert(kernel_message_read(&fault_position, &fault));
    assert(strstr(fault.text, "MemManage CFSR=00000082 PC=10001234 addr=20050000"));
    assert(strstr(fault.text, "; Segmentation Fault"));
    assert(fault.text[strlen(fault.text) - 1] != '\n');
    assert(console_tail != fault_tail);
    for (size_t i = 0; i < strlen(fault.text); i++)
    {
        assert(console_output[(fault_tail + i) % sizeof console_output] == fault.text[i]);
    }

    assert(console_output[(console_tail + sizeof console_output - 1) % sizeof console_output] == '\n');
    assert(b->state == PROCESS_UNUSED && !process_exists(second) && switches == 1);
    assert(kernel_process_exit_reason(second) == PROCESS_EXIT_CRASHED);
    kernel_set_foreground_process(0);
    kernel_current[0] = NULL;
    assert(!process_kill(second));
    kernel_heap_info(&heap);
    assert(!b->arena_owned);

    kernel_set_foreground_process(replacement);
    for (unsigned i = 0; i < 7; i++)
    {
        uint32_t id = process_create_sized("fault", entry, NULL, 256);
        assert(id);
        struct thread *t = &threads[1];
        kernel_current[0] = t;
        uint64_t position = dmesg_end;
        static const uint32_t cfsr[] = {0x00100000, 0x02000000, 0x10, 0x82, 0, 0x82, 0x20};
        static const unsigned kind[] = {2, 2, 1, 3, 3, 1, 1};
        static const char *reason[] = {"Stack Overflow", "Divide by Zero", "Stack Overflow", "Segmentation Fault", NULL, "Stack Overflow", NULL};
        uint32_t address = i == 5 ? (uintptr_t)t->arena + 8 : 0;
        fault_tail = console_tail;
        assert(kernel_process_fault_details(cfsr[i], address, 0, kind[i]));
        assert(console_tail == fault_tail);
        assert(t->state == PROCESS_UNUSED && !process_exists(id));
        assert(kernel_process_exit_reason(id) == PROCESS_EXIT_CRASHED);
        assert(kernel_message_read(&position, &fault));
        if (reason[i])
        {
            assert(strstr(fault.text, "; ") && strcmp(strstr(fault.text, "; ") + 2, reason[i]) == 0);
        }

        else
        {
            assert(!strstr(fault.text, "; "));
        }

        kernel_current[0] = NULL;
    }

    kernel_set_foreground_process(0);
    assert(!process_create_with_heap("oversize", entry, NULL, 256, KERNEL_ARENA_SIZE));
    assert(!process_create_with_heap("stack", entry, NULL, KERNEL_ARENA_SIZE, 0));
    fail_arena = true;
    assert(!process_create_sized("no memory", entry, NULL, 256));
    fail_arena = false;
    uint32_t overflow = process_create_sized("overflow", entry, NULL, 256);
    assert(overflow);
    struct thread *overflowed = &threads[1];
    overflowed->sp = NULL;
    overflowed->on_core = true;
    kernel_current[0] = overflowed;
    uint64_t overflow_position = dmesg_end;
    fault_tail = console_tail;
    kernel_set_foreground_process(overflow);
    kernel_pick_next();
    assert(console_tail != fault_tail);
    kernel_set_foreground_process(0);
    assert(overflowed->state == PROCESS_UNUSED && !process_exists(overflow));
    assert(kernel_message_read(&overflow_position, &fault));
    assert(strstr(fault.text, "; Stack Overflow"));
    kernel_current[0] = NULL;
    kernel_heap_info(&heap);
    assert(!overflowed->arena_owned);
    size_t head = console_head, tail = console_tail;
    privileged = false;
    kernel_console_drain();
    assert(console_head == head && console_tail == tail);
    privileged = true;

    assert(sizeof(struct shared_memory_value) == 43 && offsetof(struct shared_memory_value, value) == 43);
    assert(shared_count() == 0);
    assert(shared_register("can.rx", SHARED_TYPE_BYTES, 8));
    assert(shared_register("can.rx", SHARED_TYPE_BYTES, 8));
    assert(shared_find("can.rx")->index == 0 && shared_find("can.rx")->count == 0);
    assert(shared_register_result("can.rx", SHARED_TYPE_BYTES, 9) == SHARED_EXISTS);
    assert(shared_register("value", SHARED_TYPE_U32, 0));
    assert(shared_register_result("bad", SHARED_TYPE_BYTES, SHARED_VALUE_MAX_SIZE + 1) == SHARED_TOO_LARGE);
    uint8_t can[] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t oversized[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    uptime_ticks = 123;
    assert(shared_publish("can.rx", can, sizeof can));
    assert(shared_publish_result("can.rx", oversized, sizeof oversized) == SHARED_TOO_LARGE);
    uint32_t value = 0x12345678;
    assert(shared_publish_result("value", &value, sizeof value) == SHARED_OK);
    assert(shared_publish_result("value", &value, sizeof value - 1) == SHARED_TYPE_MISMATCH);
    assert(!shared_publish("missing", can, sizeof can));
    uint8_t buffer[SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE] __attribute__((aligned(8)));
    struct shared_memory_value *shared_entry = (struct shared_memory_value *)buffer;
    assert(shared_read("can.rx", shared_entry, sizeof buffer));
    assert(strcmp(shared_entry->key, "can.rx") == 0 && shared_entry->len == 8 && shared_entry->max_len == 8);
    assert(shared_entry->index == 0 && shared_entry->count == 1 && shared_entry->timestamp == 123000);
    assert(memcmp(shared_entry->value, can, sizeof can) == 0);
    assert(shared_read_result("can.rx", shared_entry, SHARED_VALUE_HEADER_SIZE) == SHARED_TOO_SMALL);
    assert(shared_snapshot(1, shared_entry, sizeof buffer) && strcmp(shared_entry->key, "value") == 0);
    assert(memcmp(shared_entry->value, &value, sizeof value) == 0 && shared_entry->index == 1 && shared_entry->count == 1);
    assert(!shared_snapshot(2, shared_entry, sizeof buffer));
    struct shared_pool_info shared_info;
    assert(shared_info_result(&shared_info) == SHARED_OK);
    assert(shared_info.capacity == SHARED_POOL_SIZE && shared_info.count == 2);
    assert(shared_info.now_us == 123000);
    assert(shared_info.used == 2 * SHARED_VALUE_HEADER_SIZE + 8 + 4);
    assert(shared_publish("can.rx", can, sizeof can));
    assert(shared_read("can.rx", shared_entry, sizeof buffer) && shared_entry->index == 0 && shared_entry->count == 2);

    const struct shared_view *value_view = shared_lookup("value");
    assert(value_view && (uintptr_t)value_view->value % 8 == 0 && value_view->type == SHARED_TYPE_U32);
    assert(value_view->sequence == 2);
    assert(!shared_lookup("missing"));
    uint32_t direct = 0;
    size_t direct_length = 0;
    assert(shared_view_read(value_view, &direct, sizeof direct, &direct_length) && direct == value && direct_length == sizeof direct);
    assert(!shared_view_read(value_view, &direct, sizeof direct - 1, &direct_length));
    uint32_t replacement_value = 0x87654321;
    assert(shared_publish("value", &replacement_value, sizeof replacement_value));
    assert(shared_lookup("value") == value_view && shared_view_read(value_view, &direct, sizeof direct, &direct_length) && direct == replacement_value);
    assert(value_view->sequence == 4);
    const struct shared_view *bytes_view = shared_lookup("can.rx");
    uint8_t direct_bytes[8];
    assert(bytes_view && shared_view_read(bytes_view, direct_bytes, sizeof direct_bytes, &direct_length));
    assert(direct_length == sizeof direct_bytes && memcmp(direct_bytes, can, sizeof can) == 0);

    assert(shared_register("flag", SHARED_TYPE_BOOL, 0));
    memset(shared_entry->value, 0xa5, 8);
    assert(shared_read("flag", shared_entry, sizeof buffer));
    assert(shared_entry->len == 0 && shared_entry->count == 0 && shared_entry->value[0] == 0);
    const struct shared_view *flag_view = shared_lookup("flag");
    bool flag = true;
    assert(flag_view && shared_view_read(flag_view, &flag, sizeof flag, &direct_length) && !flag && !direct_length);
    assert(shared_register("signed", SHARED_TYPE_I16, 0));
    memset(shared_entry->value, 0xa5, 8);
    assert(shared_snapshot(3, shared_entry, sizeof buffer));
    assert(shared_entry->len == 0 && shared_entry->count == 0 && shared_entry->value[0] == 0 && shared_entry->value[1] == 0);

    char key[SHARED_KEY_SIZE];
    for (unsigned i = 0; i < SHARED_POOL_SIZE; i++)
    {
        snprintf(key, sizeof key, "fill%u", i);
        enum shared_status status = shared_register_result(key, SHARED_TYPE_BYTES, SHARED_VALUE_MAX_SIZE);
        if (status == SHARED_FULL)
        {
            break;
        }

        assert(status == SHARED_OK);
    }

    assert(shared_register_result("full", SHARED_TYPE_BYTES, SHARED_VALUE_MAX_SIZE) == SHARED_FULL);

    uint32_t parent = process_create_sized("parent", entry, NULL, 256);
    assert(parent);
    struct thread *owner = thread_by_id(parent);
    assert(owner);
    kernel_current[0] = owner;
    owner->on_core = true;
    void *argument = kernel_malloc(32);
    assert(argument);
    uint32_t child = thread_spawn("child", entry, argument, 256);
    assert(child && child != parent);
    struct thread *worker = thread_by_id(child);
    assert(worker);
    assert(worker->process_id == parent && !worker->process_owner);
    assert(worker->arena == owner->arena && worker->heap_start == owner->heap_start);
    assert(worker->stack_limit && worker->stack_limit != owner->stack_limit);
    assert(process_writable(worker, (uintptr_t)argument, 32));
    kernel_heap_info(&heap);
    assert(heap.thread_stack_bytes == 256);

    kernel_current[0] = worker;
    worker->on_core = true;
    assert(process_current_id() == parent && thread_current_id() == child);
    void *child_allocation = kernel_malloc(16);
    assert(child_allocation && owner->heap_bytes == 48);
    kernel_free(child_allocation);
    assert(owner->heap_bytes == 32);
    assert(process_cancel(parent) && worker->cancel_requested && process_cancelled());

    worker->on_core = false;
    assert(process_kill(child));
    kernel_current[0] = owner;
    kernel_heap_info(&heap);
    assert(!worker->thread_stack_allocation && heap.thread_stack_bytes == 0);
    owner->cancel_requested = false;
    uint32_t second_child = thread_spawn("child2", entry, argument, 256);
    assert(second_child);
    struct thread *second_worker = thread_by_id(second_child);
    assert(second_worker);
    second_worker->on_core = true;
    kernel_current[0] = second_worker;
    owner->on_core = false;
    assert(process_kill(parent));
    assert(second_worker->state == PROCESS_EXITING);
    kernel_current[0] = NULL;
    kernel_heap_info(&heap);
    assert(owner->arena_owned);
    second_worker->on_core = false;
    second_worker->state = PROCESS_UNUSED;
    kernel_heap_info(&heap);
    assert(!owner->arena_owned);

    parent = process_create_sized("nested", entry, NULL, 256);
    assert(parent);
    owner = thread_by_id(parent);
    assert(owner);
    kernel_current[0] = owner;
    child = thread_spawn("faulting child", entry, NULL, 256);
    assert(child && child != parent);
    worker = thread_by_id(child);
    assert(worker);
    kernel_set_foreground_process(parent);
    kernel_current[0] = worker;
    fault_tail = console_tail;
    fault_position = dmesg_end;
    assert(kernel_process_fault_details(0x82, 0, 0, 1));
    assert(console_tail != fault_tail);
    assert(kernel_message_read(&fault_position, &fault));
    assert(strstr(fault.text, "faulting child") && strstr(fault.text, "MemManage"));
    assert(kernel_process_exit_reason(parent) == PROCESS_EXIT_CRASHED);
    assert(worker->state == PROCESS_UNUSED && process_exists(parent));
    kernel_set_foreground_process(0);
    kernel_current[0] = NULL;
    assert(process_kill(parent));

    parent = process_create_sized("display", entry, NULL, 256);
    assert(parent);
    owner = thread_by_id(parent);
    kernel_current[0] = owner;
    assert(!shared_region_claim("lcd", 0, 320));
    assert(!shared_region_claim("lcd", 321, 320));
    struct shared_region *region = shared_region_claim("lcd", 240, 320);
    assert(region && region == shared_region_memory() && (uintptr_t)region % 32 == 0);
    assert(region->width == 240 && region->height == 320 && region->stride == 480 && region->format == SHARED_REGION_RGB565);
    assert(shared_region_lookup("lcd") == region && !shared_region_lookup("missing"));
    assert(shared_region_claim("lcd", 240, 320) == region && !shared_region_claim("other", 240, 320));
    assert(shared_region_lock(region));
    *shared_region_pixel(region, 239, 319) = shared_region_color(255, 0, 0);
    assert(*shared_region_pixel(region, 239, 319) == 0xf800 && !shared_region_pixel(region, 240, 0));
    struct shared_region_rect rect = {.x = 10, .y = 20, .width = 2, .height = 3};
    assert(shared_region_dirty(region, &rect));
    rect = (struct shared_region_rect){.x = 11, .y = 22, .width = 3, .height = 2};
    assert(shared_region_dirty(region, &rect));
    assert(shared_region_unlock(region));
    assert(shared_region_take_dirty(region, &rect));
    assert(rect.x == 0 && rect.y == 0 && rect.width == 32 && rect.height == 32);
    assert(!shared_region_take_dirty(region, &rect));
    assert(shared_region_set_brightness(region, 128) && shared_region_brightness(region) == 128);
    assert(!shared_region_set_brightness(region, 256));
    rect = (struct shared_region_rect){.x = 239, .y = 319, .width = 1, .height = 1};
    assert(shared_region_dirty(region, &rect) && shared_region_take_dirty(region, &rect));
    assert(rect.x == 224 && rect.y == 288 && rect.width == 16 && rect.height == 32);
    rect = (struct shared_region_rect){.x = 239, .y = 319, .width = 2, .height = 1};
    assert(!shared_region_dirty(region, &rect));
    kernel_current[0] = NULL;
    assert(process_kill(parent));
    assert(!shared_region_lookup("lcd") && region->generation == 2);
    puts("arena tests passed");
}
