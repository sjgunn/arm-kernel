#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main dmesg_main
#include "../src/apps/dmesg.c"
#undef main

static struct message_info messages[5];
static unsigned message_count;
static char output[10][256];
static unsigned printed;
static unsigned blocks, active_blocks;

bool kernel_message_read(uint64_t *position, struct message_info *info)
{
    if (*position >= message_count)
    {
        return false;
    }

    *info = messages[(*position)++];
    return true;
}

bool process_cancelled(void)
{
    return false;
}

void process_print_begin(void)
{
    assert(!active_blocks);
    active_blocks++;
}

void process_print_end(void)
{
    assert(active_blocks);
    active_blocks--;
    blocks++;
}

void process_printf(const char *format, ...)
{
    assert(printed < sizeof output / sizeof output[0]);
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output[printed], sizeof output[printed], format, args);
    va_end(args);
    assert(n >= 0 && n < 160);
    printed++;
}

int main(void)
{
    messages[0] = (struct message_info){.tick = 0, .severity = SEVERITY_NORMAL, .category = "kernel", .text = "started"};
    messages[1] = (struct message_info){.tick = 1234, .severity = SEVERITY_WARNING, .category = "heap", .text = "low"};
    messages[2] = (struct message_info){.tick = 1235, .severity = SEVERITY_ERROR, .category = "app", .text = "failed"};
    messages[3] = (struct message_info){.tick = UINT32_MAX, .severity = SEVERITY_CRITICAL};
    memset(messages[3].category, 'c', KERNEL_MESSAGE_CATEGORY_SIZE - 1);
    memset(messages[3].text, 't', KERNEL_MESSAGE_TEXT_SIZE - 1);
    messages[4] = (struct message_info){.tick = 2, .severity = (enum severity)9, .category = "unknown", .text = "fallback"};
    message_count = 5;
    char *argv[] = {"dmesg"};
    struct process_context context = {.argc = 1, .argv = argv};
    app_dmesg.entry(context.argc, context.argv);
    assert(printed == 10);
    assert(blocks == 5 && !active_blocks);
    for (unsigned i = 0; i < printed; i += 2)
    {
        strcat(output[i], output[i + 1]);
    }

    assert(strcmp(output[0], "\x1b[32m[    0.000]\x1b[0m \x1b[38;5;208mkernel\x1b[0m: started\x1b[0m\n") == 0);
    assert(strcmp(output[2], "\x1b[32m[    1.234]\x1b[0m \x1b[38;5;208mheap\x1b[0m: \x1b[33mlow\x1b[0m\n") == 0);
    assert(strcmp(output[4], "\x1b[32m[    1.235]\x1b[0m \x1b[38;5;208mapp\x1b[0m: \x1b[31mfailed\x1b[0m\n") == 0);
    assert(strstr(output[6], "\x1b[32m[4294967.295]\x1b[0m \x1b[38;5;208mccccccccccccccc\x1b[0m: \x1b[1;91mtttttttttt") != NULL);
    assert(strstr(output[6], "\x1b[0m\n") != NULL);
    assert(strcmp(output[8], "\x1b[32m[    0.002]\x1b[0m \x1b[38;5;208munknown\x1b[0m: fallback\x1b[0m\n") == 0);
    for (unsigned i = 0; i < printed; i += 2)
    {
        assert(strstr(output[i], "normal") == NULL && strstr(output[i], "warning") == NULL && strstr(output[i], "error") == NULL && strstr(output[i], "critical") == NULL);
    }

    puts("dmesg tests passed");
    return 0;
}
