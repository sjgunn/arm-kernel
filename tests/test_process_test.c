#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main test_main
#include "../src/apps/test.c"
#undef main

static char output[160];
static size_t used;
static unsigned sleeps;
static bool published;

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
    if (strcmp(text, "1") == 0)
    {
        *id = 1;
    }

    else if (strcmp(text, "2") == 0)
    {
        *id = 2;
    }

    else if (strcmp(text, "3") == 0)
    {
        *id = 3;
    }

    else
    {
        return false;
    }

    return true;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 500);
    sleeps++;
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

int main(void)
{
    assert(!app_test.shell);
    char *zero[] = {"test", "0"};
    struct process_context context = {.argc = 2, .argv = zero};
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing stack overflow\nError not caught: 0\n") == 0);
    assert(sleeps == 0);
    char *one[] = {"test", "1"};
    context.argv = one;
    output[0] = '\0';
    used = 0;
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing illegal memory access\nError not caught: 00000000\n") == 0);
    char *two[] = {"test", "2"};
    context.argv = two;
    output[0] = '\0';
    used = 0;
    app_test.entry(context.argc, context.argv);
    assert(strcmp(output, "Testing division by zero\nError not caught: 0\n") == 0);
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
    puts("test process tests passed");
}
