#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define main test_main
#include "../src/apps/test.c"
#undef main

static char output[512];
static size_t used;
static unsigned sleeps;
static bool published;
static bool display_available, cancelled, locked;
static bool uncapped;
static unsigned cancel_after, locks, unlocks, allocations, frees, tick_calls;
static uint32_t now;
static size_t allocation_size;
static uint8_t last_brightness;
static const char *lookup_name;
static struct
{
    struct shared_region header;
    uint16_t pixels[64 * 64];
} display;

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof output - used);
    used += (size_t)n;
}

bool process_parse_int(const char *text, uint32_t *id)
{
    if (!text || !*text)
    {
        return false;
    }

    uint32_t value = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        value = value * 10 + (unsigned)(*text - '0');
    }

    *id = value;
    return true;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 10 || ms <= 1000);
    now += ms;
    sleeps++;
    if (display_available && display.header.active)
    {
        display.header.frames++;
    }

    if (cancel_after && sleeps >= cancel_after)
    {
        cancelled = true;
    }
}

uint32_t kernel_ticks(void)
{
    if (uncapped)
    {
        now++;
        if (++tick_calls >= 6)
        {
            cancelled = true;
        }
    }

    return now;
}

bool process_cancelled(void)
{
    return cancelled;
}

struct shared_region *shared_region_lookup(const char *name)
{
    lookup_name = name;
    return display_available ? &display.header : NULL;
}

bool kernel_mutex_lock_cancelable(struct kernel_mutex *mutex)
{
    assert(mutex == &display.header.mutex && !locked);
    locked = true;
    locks++;
    return true;
}

void kernel_mutex_unlock(struct kernel_mutex *mutex)
{
    assert(mutex == &display.header.mutex && locked);
    locked = false;
    unlocks++;
}

void *kernel_malloc(size_t size)
{
    allocation_size = size;
    allocations++;
    return malloc(size);
}

void kernel_free(void *memory)
{
    frees++;
    free(memory);
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    assert(key && (type == SHARED_TYPE_U32 || type == SHARED_TYPE_F32 || type == SHARED_TYPE_STRING || type == SHARED_TYPE_BYTES));
    assert(max_len <= SHARED_VALUE_MAX_SIZE);
    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    assert(key && value);
    if (strcmp(key, "can.rx") == 0 && len > 8)
    {
        return SHARED_TOO_LARGE;
    }

    if (strcmp(key, "st7789t3:brightness") == 0)
    {
        assert(len == sizeof last_brightness);
        memcpy(&last_brightness, value, len);
    }

    published = true;
    return SHARED_OK;
}

enum shared_status shared_read_result(const char *key, struct shared_memory_value *out, size_t capacity)
{
    assert(strcmp(key, "can.rx") == 0 && capacity >= SHARED_VALUE_HEADER_SIZE + 8);
    out->len = 8;
    out->index = 3;
    out->count = 4;
    static const uint8_t can[] = {1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    memcpy(out->value, can, sizeof can);
    return SHARED_OK;
}

static void reset_display(void)
{
    memset(&display, 0, sizeof display);
    display.header.width = 64;
    display.header.height = 64;
    display.header.stride = 128;
    display.header.format = SHARED_REGION_RGB565;
    display.header.active = 1;
    display.header.generation = 1;
    display_available = true;
    cancelled = locked = false;
    uncapped = false;
    sleeps = locks = unlocks = allocations = frees = 0;
    tick_calls = now = 0;
    cancel_after = 0;
    output[0] = '\0';
    used = 0;
}

int main(void)
{
    assert(!app_test.shell);
    char *zero[] = {"test", "0"};
    struct process_context context = {.argc = 2, .argv = zero};
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing stack overflow\nKernel Error! not caught: 0\n") == 0);
    assert(sleeps == 0);
    char *one[] = {"test", "1"};
    context.argv = one;
    output[0] = '\0';
    used = 0;
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing illegal memory access\nKernel Error! not caught: 00000000\n") == 0);
    char *two[] = {"test", "2"};
    context.argv = two;
    output[0] = '\0';
    used = 0;
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing division by zero\nKernel Error! not caught: 0\n") == 0);
    char *three[] = {"test", "3"};
    context.argv = three;
    output[0] = '\0';
    used = 0;
    assert(app_test.entry(context.argc, context.argv) == EXIT_SUCCESS);
    assert(published && strstr(output, "shared publish test: ok (index 3, count 4"));
    char *publish[] = {"test", "publish"};
    context.argv = publish;
    output[0] = '\0';
    used = 0;
    assert(app_test.entry(context.argc, context.argv) == EXIT_SUCCESS);
    char *brightness[] = {"test", "4", "128"};
    assert(app_test.entry(3, brightness) == EXIT_SUCCESS && last_brightness == 128);
    char *invalid_brightness[] = {"test", "4", "256"};
    assert(app_test.entry(3, invalid_brightness) == EXIT_FAILURE);

    reset_display();
    display_available = false;
    char *missing[] = {"test", "5", "1"};
    assert(app_test.entry(3, missing) == EXIT_FAILURE && strstr(output, "start st7789t3"));
    assert(sleeps == 50);

    reset_display();
    cancel_after = 3;
    char *ball[] = {"test", "5", "1", "--key", "lcd"};
    assert(app_test.entry(5, ball) == EXIT_SUCCESS);
    assert(strcmp(lookup_name, "lcd") == 0 && sleeps == 3 && locks == 4 && unlocks == 4);
    assert(*shared_region_pixel(&display.header, 6, 4) == 0x07ff);
    assert(*shared_region_pixel(&display.header, 5, 4) == 0 && *shared_region_pixel(&display.header, 2, 2) == 0);

    reset_display();
    cancel_after = 8;
    char *fire[] = {"test", "5", "2"};
    assert(app_test.entry(3, fire) == EXIT_SUCCESS);
    assert(allocations == 1 && frees == 1 && allocation_size == 16 * 16);
    assert(sleeps == 8 && locks == 9 && unlocks == 9);
    assert(*shared_region_pixel(&display.header, 0, 63) == 0xffff);
    bool flame = false;
    for (unsigned y = 0; y < 60 && !flame; y++)
    {
        for (unsigned x = 0; x < 64; x++)
        {
            if (*shared_region_pixel(&display.header, x, y))
            {
                flame = true;
                break;
            }
        }
    }

    assert(flame);

    reset_display();
    cancel_after = 32;
    assert(app_test.entry(3, fire) == EXIT_SUCCESS);
    assert(strstr(output, "render ") && strstr(output, "display ") && strstr(output, "FPS"));

    reset_display();
    uncapped = true;
    char *fast[] = {"test", "5", "2", "--fps", "0"};
    assert(app_test.entry(5, fast) == EXIT_SUCCESS && sleeps == 0);
    puts("test process tests passed");
}
