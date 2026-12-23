#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main run_main
#include "../src/apps/run.c"
#undef main
#define main attach_main
#include "../src/apps/attach.c"
#undef main

static char output[160];
static uint32_t launched, attached;
static bool foreground, from_console;

void process_format_args(int argc, char **argv, char *text, size_t size)
{
    if (argc > 1)
    {
        snprintf(text, size, "args %s", argv[1]);
    }

    else
    {
        snprintf(text, size, "no args");
    }
}

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
}

int process_stack_args(int argc, char **argv, size_t *stack)
{
    (void)argc;
    (void)argv;
    (void)stack;
    return 0;
}

uint32_t process_launch_sized(const char *name, int argc, char **argv, bool fg, bool console, size_t stack)
{
    assert(strcmp(name, "bench") == 0);
    assert((argc == 1 && strcmp(argv[0], "bench") == 0) ||
           (argc == 2 && strcmp(argv[1], "integer") == 0));
    assert(!fg && console && stack == 0);
    foreground = fg;
    from_console = console;
    return launched;
}

bool process_parse_int(const char *text, uint32_t *id)
{
    if (strcmp(text, "42") != 0)
    {
        return false;
    }

    *id = 42;
    return true;
}

bool process_attach(uint32_t id)
{
    return id == attached;
}

uint32_t process_id(void)
{
    return 0;
}

int main(void)
{
    char *args[] = {"run", "bench", "integer"};
    struct process_context context = {.argc = 3, .argv = args};
    launched = 42;
    app_run.entry(context.argc, context.argv);
    assert(!foreground && from_console && strcmp(output, "started bench (pid 42) with args integer\n") == 0);

    char *no_args[] = {"run", "bench"};
    context = (struct process_context){.argc = 2, .argv = no_args};
    app_run.entry(context.argc, context.argv);
    assert(!foreground && from_console && strcmp(output, "started bench (pid 42) with no args\n") == 0);

    char *attach_args[] = {"attach", "42"};
    context = (struct process_context){.argc = 2, .argv = attach_args};
    attached = 42;
    app_attach.entry(context.argc, context.argv);
    assert(strcmp(output, "attached to process 42; Ctrl-C detaches\n") == 0);
    attached = 0;
    app_attach.entry(context.argc, context.argv);
    assert(strcmp(output, "Process 42 is not a running process\n") == 0);
    puts("run/attach tests passed");
}
