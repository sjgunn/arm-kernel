#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main kill_main
#include "../src/apps/kill.c"
#undef main

static char output[160];
static uint32_t target;
static bool idle, service;
static unsigned kills, cancels;

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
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

    else if (strcmp(text, "4") == 0)
    {
        *id = 4;
    }

    else
    {
        return false;
    }

    return true;
}

bool process_is_idle(uint32_t id)
{
    target = id;
    return idle;
}

bool kernel_process_service(uint32_t id)
{
    return service && id == 1;
}

bool process_kill(uint32_t id)
{
    assert(id == target);
    kills++;
    return true;
}

bool process_cancel(uint32_t id)
{
    assert(id == target);
    cancels++;
    return true;
}

static void run(char **argv, int argc)
{
    struct process_context context = {.argc = argc, .argv = argv};
    app_kill.entry(context.argc, context.argv);
}

int main(void)
{
    char *console[] = {"kill", "1"};
    service = true;
    run(console, 2);
    assert(strcmp(output, "Cannot kill a system process\n") == 0 && !kills && !cancels);
    service = false;

    idle = true;
    char *idle_thread[] = {"kill", "2"};
    run(idle_thread, 2);
    assert(strcmp(output, "Cannot kill a system process\n") == 0 && !kills && !cancels);
    char *force_idle[] = {"kill", "-9", "3"};
    run(force_idle, 3);
    assert(strcmp(output, "Cannot kill a system process\n") == 0 && !kills && !cancels);

    idle = false;
    char *normal[] = {"kill", "4"};
    run(normal, 2);
    assert(cancels == 1 && !kills && strcmp(output, "Stop requested for process 4\n") == 0);
    char *force[] = {"kill", "-9", "4"};
    run(force, 3);
    assert(cancels == 1 && kills == 1 && strcmp(output, "Killed process 4\n") == 0);

    puts("kill tests passed");
    return 0;
}
