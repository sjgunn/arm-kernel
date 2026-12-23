#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main watch_main
#include "../src/apps/watch.c"
#undef main

static char output[4096];
static size_t used;
static bool cancelled, in_block;
static unsigned invocations, sleeps, begins, ends;
static uint32_t period;

void process_print(const char *text)
{
    size_t length = strlen(text);
    assert(used + length < sizeof output);
    memcpy(output + used, text, length);
    used += length;
    output[used] = '\0';
}

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
    used += (size_t)length;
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
    return cancelled;
}

void process_sleep(uint32_t ms)
{
    period = ms;
    sleeps++;
    if (sleeps == 2)
    {
        cancelled = true;
    }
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

    if (!parsed)
    {
        return false;
    }

    *value = parsed;
    return true;
}

bool process_known(const char *name)
{
    return strcmp(name, "top") == 0;
}

bool process_invoke(const char *name, int argc, char **argv, int *result)
{
    assert(strcmp(name, "top") == 0 && argc == 2 && strcmp(argv[0], "top") == 0 && strcmp(argv[1], "arg") == 0);
    invocations++;
    process_print("target\n");
    *result = invocations == 1 ? 1 : 0;
    return true;
}

static void reset(void)
{
    output[0] = '\0';
    used = 0;
    cancelled = in_block = false;
    invocations = sleeps = begins = ends = 0;
    period = 0;
}

int main(void)
{
    char *args[] = {"watch", "-n", "500", "top", "arg"};
    assert(app_watch.entry(5, args) == EXIT_SUCCESS);
    assert(invocations == 2 && sleeps == 2 && period == 500 && begins == 2 && ends == 2);
    assert(strstr(output, "\x1b[?2026h") && strstr(output, "\x1b[2J") && strstr(output, "\x1b[H"));
    assert(strstr(output, "\x1b[J\x1b[?2026l") && strstr(output, "target\n"));
    assert(strstr(strstr(output, "\x1b[2J") + 1, "\x1b[2J") == NULL);

    reset();
    char *compact[] = {"watch", "-n250", "top", "arg"};
    assert(app_watch.entry(4, compact) == EXIT_SUCCESS && period == 250);

    reset();
    char *invalid[] = {"watch", "-n", "0", "top"};
    assert(app_watch.entry(4, invalid) == EXIT_FAILURE && strstr(output, "usage: watch"));

    reset();
    char *decimal[] = {"watch", "-n", "0.5", "top"};
    assert(app_watch.entry(4, decimal) == EXIT_FAILURE && strstr(output, "usage: watch"));

    reset();
    char *missing[] = {"watch", "missing"};
    assert(app_watch.entry(2, missing) == EXIT_FAILURE && strstr(output, "unknown process: missing"));

    reset();
    char *recursive[] = {"watch", "watch"};
    assert(app_watch.entry(2, recursive) == EXIT_FAILURE && strstr(output, "usage: watch"));
    puts("watch tests passed");
}
