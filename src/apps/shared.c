#include "../process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TABLE_WIDTH 128
#define INDEX_WIDTH 3
#define KEY_WIDTH 25
#define TYPE_WIDTH 8
#define LENGTH_WIDTH 7
#define COUNT_WIDTH 8
#define TIME_WIDTH 10
#define VALUE_WIDTH 45
#define FRAME "\x1b[36m"
#define RESET "\x1b[0m"
#define DIM "\x1b[2m"
#define GREEN "\x1b[32m"
#define YELLOW "\x1b[33m"

static uint64_t little_endian(const uint8_t *value, size_t length)
{
    uint64_t result = 0;
    for (size_t i = 0; i < length; i++)
    {
        result |= (uint64_t)value[i] << (i * 8);
    }

    return result;
}

static void fit_text(char *out, size_t size, const char *text)
{
    if (size < 4)
    {
        if (size)
        {
            out[0] = '\0';
        }

        return;
    }

    size_t length = strlen(text);
    if (length < size)
    {
        memcpy(out, text, length + 1);
    }

    else
    {
        memcpy(out, text, size - 4);
        memcpy(out + size - 4, "...", 4);
    }
}

static void format_value(const struct shared_memory_value *entry, char *out, size_t size)
{
    if (!entry->count)
    {
        snprintf(out, size, "<unpublished>");
        return;
    }

    uint64_t raw = entry->len && entry->len <= sizeof raw ? little_endian(entry->value, entry->len) : 0;
    switch (entry->type)
    {
    case SHARED_TYPE_BOOL:
        snprintf(out, size, "%s", entry->value[0] ? "true" : "false");
        break;

    case SHARED_TYPE_I8:
    {
        int8_t value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%d", (int)value);
        break;
    }

    case SHARED_TYPE_U8:
        snprintf(out, size, "%u", (unsigned)entry->value[0]);
        break;

    case SHARED_TYPE_I16:
    {
        int16_t value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%d", (int)value);
        break;
    }

    case SHARED_TYPE_U16:
        snprintf(out, size, "%u", (unsigned)raw);
        break;

    case SHARED_TYPE_I32:
    {
        int32_t value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%ld", (long)value);
        break;
    }

    case SHARED_TYPE_U32:
        snprintf(out, size, "%lu", (unsigned long)raw);
        break;

    case SHARED_TYPE_I64:
    {
        int64_t value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%lld", (long long)value);
        break;
    }

    case SHARED_TYPE_U64:
        snprintf(out, size, "%llu", (unsigned long long)raw);
        break;

    case SHARED_TYPE_F32:
    {
        float value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%.9g", (double)value);
        break;
    }

    case SHARED_TYPE_F64:
    {
        double value;
        memcpy(&value, entry->value, sizeof value);
        snprintf(out, size, "%.17g", value);
        break;
    }

    case SHARED_TYPE_STRING:
    {
        size_t length = entry->len < size - 1 ? entry->len : size - 1;
        for (size_t i = 0; i < length; i++)
        {
            unsigned char character = entry->value[i];
            out[i] = character >= 0x20 && character <= 0x7e ? (char)character : '.';
        }

        out[length] = '\0';
        if (entry->len >= size)
        {
            memcpy(out + size - 4, "...", 4);
        }

        break;
    }

    case SHARED_TYPE_BYTES:
    {
        size_t used = 0;
        unsigned i = 0;
        for (; i < entry->len && used + 6 < size; i++)
        {
            if (i)
            {
                out[used++] = ' ';
            }

            used += (size_t)snprintf(out + used, size - used, "%02x", (unsigned)entry->value[i]);
        }

        if (i < entry->len && used + 3 < size)
        {
            memcpy(out + used, "...", 4);
        }

        else
        {
            out[used] = '\0';
        }

        break;
    }

    default:
        snprintf(out, size, "<unknown>");
        break;
    }
}

static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_print(app_shared.usage);
        return EXIT_FAILURE;
    }

    uint8_t buffer[SHARED_VALUE_HEADER_SIZE + SHARED_VALUE_MAX_SIZE] __attribute__((aligned(8)));
    struct shared_memory_value *entry = (struct shared_memory_value *)buffer;
    char title[128];
    struct shared_pool_info info;
    if (!shared_info(&info))
    {
        process_printf("shared: could not read pool\n");
        return EXIT_FAILURE;
    }

    process_print(FRAME "╔══════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════╗\n");
    snprintf(title, sizeof title, "Shared: %lu entries, %lu/%lu bytes", (unsigned long)info.count, (unsigned long)info.used, (unsigned long)info.capacity);
    process_printf(FRAME "║ " RESET "%s%*s" FRAME "║\n", title, 128 - (int)strlen(title) - 3, "");
    process_print(FRAME "╠═════╤═══════════════════════════╤══════════╤═════════╤══════════╤════════════╤═══════════════════════════════════════════════╣\n");
    process_print(FRAME "║ IDX │ KEY                       │ TYPE     │ LEN/MAX │ COUNT    │ AGO        │ VALUE / HEX                                   ║\n");

    for (uint32_t i = 0; i < info.count; i++)
    {
        if (shared_snapshot(i, entry, sizeof buffer))
        {
            char length[16], index[32], time[32], count[16], value[VALUE_WIDTH + 1];
            char key_text[KEY_WIDTH + 1], type_text[TYPE_WIDTH + 1], length_text[LENGTH_WIDTH + 1];
            char index_text[INDEX_WIDTH + 1], time_text[TIME_WIDTH + 1], value_text[VALUE_WIDTH + 1];
            char count_text[COUNT_WIDTH + 1];

            snprintf(length, sizeof length, "%3u/%3u", (unsigned)entry->len, (unsigned)entry->max_len);
            snprintf(index, sizeof index, "%u", (unsigned)entry->index);
            if (entry->count)
            {
                uint64_t age = info.now_us > entry->timestamp ? info.now_us - entry->timestamp : 0;
                snprintf(time, sizeof time, "%6llu.%03llu", (unsigned long long)(age / 1000000), (unsigned long long)(age % 1000000 / 1000));
            }

            else
            {
                snprintf(time, sizeof time, "-");
            }

            snprintf(count, sizeof count, "%lu", (unsigned long)entry->count);
            format_value(entry, value, sizeof value);

            fit_text(key_text, sizeof key_text, entry->key);
            fit_text(type_text, sizeof type_text, shared_type_name((enum shared_type)entry->type));
            fit_text(length_text, sizeof length_text, length);
            fit_text(index_text, sizeof index_text, index);
            fit_text(count_text, sizeof count_text, count);
            fit_text(time_text, sizeof time_text, time);
            fit_text(value_text, sizeof value_text, value);

            process_printf(FRAME "║" RESET " %*s " FRAME "│" RESET " %-*s " FRAME "│" RESET " %-*s " FRAME "│" RESET " %-*s " FRAME "│" RESET " %*s " FRAME "│" RESET " %-*s " FRAME "│" RESET " %-*s " FRAME "║" RESET "\n",
                           INDEX_WIDTH, index_text,
                           KEY_WIDTH, key_text,
                           TYPE_WIDTH, type_text,
                           LENGTH_WIDTH, length_text,
                           COUNT_WIDTH, count_text,
                           TIME_WIDTH, time_text,
                           VALUE_WIDTH, value_text);
        }
    }

    process_print(FRAME "╚═════╧═══════════════════════════╧══════════╧═════════╧══════════╧════════════╧═══════════════════════════════════════════════╝" RESET "\n");
    return EXIT_SUCCESS;
}

const struct process app_shared = {
    .name = "shared",
    .help = "frame table of shared values",
    .usage = "usage: shared\n",
    .entry = main,
};
