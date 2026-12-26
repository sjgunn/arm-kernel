#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main shared_main
#include "../src/apps/system/shared.c"
#undef main

static char output[4096];
static size_t used;
static bool in_block;
static bool stop;
static unsigned sleeps, begins, ends;

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
    used += (size_t)length;
}

void process_print(const char *text)
{
    process_printf("%s", text);
}

void process_print_begin(void)
{
    assert(!in_block);
    in_block = true;
    begins++;
}

void process_print_end(void)
{
    assert(in_block);
    in_block = false;
    ends++;
}

bool process_cancelled(void)
{
    return stop;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 1000);
    sleeps++;
    stop = true;
}

bool process_parse_int(const char *text, uint32_t *value)
{
    if (!text || !*text)
    {
        return false;
    }

    uint32_t parsed = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        parsed = parsed * 10 + (uint32_t)(*text - '0');
    }

    *value = parsed;
    return true;
}

enum shared_status shared_info_result(struct shared_pool_info *info)
{
    *info = (struct shared_pool_info){.capacity = SHARED_POOL_SIZE, .used = 200, .count = 4, .now_us = 2001234};
    return SHARED_OK;
}

static enum shared_status mock_entry(uint32_t index, struct shared_memory_value *out)
{
    memset(out, 0, SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE);
    out->index = index;
    out->count = index + 1;
    out->timestamp = 1234;
    if (index == 0)
    {
        strcpy(out->key, "value");
        out->type = SHARED_TYPE_U32;
        out->max_len = out->len = 4;
        out->value[0] = 0x78;
        out->value[1] = 0x56;
        out->value[2] = 0x34;
        out->value[3] = 0x12;
    }

    else if (index == 1)
    {
        strcpy(out->key, "text");
        out->type = SHARED_TYPE_STRING;
        out->max_len = 32;
        out->len = 5;
        memcpy(out->value, "hello", 5);
    }

    else if (index == 2)
    {
        strcpy(out->key, "can.rx");
        out->type = SHARED_TYPE_BYTES;
        out->max_len = out->len = 8;
        static const uint8_t can[] = {1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
        memcpy(out->value, can, sizeof can);
    }

    else if (index == 3)
    {
        strcpy(out->key, "touch");
        out->type = SHARED_TYPE_BOOL;
        out->max_len = 1;
        out->len = 0;
        out->count = 0;
        out->value[0] = 0xa5;
    }

    else
    {
        return SHARED_NOT_FOUND;
    }

    return SHARED_OK;
}

enum shared_status shared_snapshot_result(uint32_t index, struct shared_memory_value *out, size_t capacity)
{
    assert(capacity >= SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE);
    return mock_entry(index, out);
}

enum shared_status shared_read_result(const char *key, struct shared_memory_value *out, size_t capacity)
{
    assert(capacity >= SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE);
    if (strcmp(key, "can.rx") == 0)
    {
        return mock_entry(2, out);
    }

    return SHARED_NOT_FOUND;
}

static unsigned visible_width(const char *line)
{
    unsigned width = 0;
    for (; *line && *line != '\n'; line++)
    {
        if (*line == '\x1b' && line[1] == '[')
        {
            line++;
            while (line[1] && line[1] != '\n' && (unsigned char)line[1] < 0x40)
            {
                line++;
            }

            if (line[1] && line[1] != '\n')
            {
                line++;
            }
        }

        else if (((unsigned char)*line & 0xc0) != 0x80)
        {
            width++;
        }
    }

    return width;
}

int main(void)
{
    char *list[] = {"shared"};
    assert(app_shared.entry(1, list) == EXIT_SUCCESS);
    assert(strstr(output, "4 entries, 200/4096 bytes"));
    assert(strstr(output, "INDEX") && strstr(output, "KEY") && strstr(output, "TYPE") && strstr(output, "LEN/MAX") && strstr(output, "COUNT") && strstr(output, "VALUE / HEX"));
    assert(strstr(output, "value") && strstr(output, "u32") && strstr(output, "305419896"));
    assert(strstr(output, "text") && strstr(output, "string") && strstr(output, "hello"));
    assert(strstr(output, "can.rx") && strstr(output, "bytes") && strstr(output, "01 23 45 67 89 ab cd ef"));
    const char *touch = strstr(output, "touch");
    assert(touch && strstr(touch, "bool") && strstr(touch, "0/  1") && strstr(touch, "0"));
    assert(!strstr(output, "-91"));
    assert(strstr(output, "  0 ") && strstr(output, "  1 ") && strstr(output, "  2 "));
    assert(strstr(output, " 2.000"));
    assert(!strstr(strstr(output, "value") + 1, "value"));
    assert(!strstr(strstr(output, "text") + 1, "text"));
    assert(!strstr(strstr(output, "can.rx") + 1, "can.rx"));
    assert(!in_block);
    assert(sleeps == 0 && begins == 0 && ends == 0);
    uint8_t buffer[SHARED_VALUE_HEADER_SIZE + 1] = {0};
    struct shared_memory_value *flag = (struct shared_memory_value *)buffer;
    flag->type = SHARED_TYPE_BOOL;
    flag->len = 1;
    flag->value[0] = 1;
    char value[8];
    format_value(flag, value, sizeof value);
    assert(strcmp(value, "1") == 0);
    for (const char *line = output; *line; line = strchr(line, '\n') + 1)
    {
        unsigned width = visible_width(line);
        if (width)
        {
            assert(width == 128);
        }

        if (!strchr(line, '\n'))
        {
            break;
        }
    }

    output[0] = '\0';
    used = 0;
    stop = false;
    char *key[] = {"shared", "can.rx"};
    assert(app_shared.entry(2, key) == EXIT_FAILURE);
    assert(strstr(output, "usage: shared"));

    output[0] = '\0';
    used = 0;
    stop = false;
    char *missing[] = {"shared", "missing"};
    assert(app_shared.entry(2, missing) == EXIT_FAILURE);
    assert(strstr(output, "usage: shared"));
    puts("shared app tests passed");
}
