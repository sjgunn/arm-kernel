#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/apps/kill.c"

static char output[160];
static uint32_t target;
static bool idle;
static unsigned kills, cancels;

void app_printf(struct app_context *context, const char *format, ...)
{
    (void)context;
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
}

bool app_parse_int(const char *text, uint32_t *id)
{
    if (strcmp(text, "1") == 0) *id = 1;
    else if (strcmp(text, "2") == 0) *id = 2;
    else if (strcmp(text, "3") == 0) *id = 3;
    else if (strcmp(text, "4") == 0) *id = 4;
    else return false;
    return true;
}

bool app_thread_idle(uint32_t id) { target = id; return idle; }
bool app_kill(uint32_t id) { assert(id == target); kills++; return true; }
bool app_cancel(uint32_t id) { assert(id == target); cancels++; return true; }

static void run(char **argv, int argc)
{
    struct app_context context = {.argc = argc, .argv = argv};
    app_kill_command.entry(&context);
}

int main(void)
{
    char *console[] = {"kill", "1"};
    run(console, 2);
    assert(strcmp(output, "Cannot kill a system thread\n") == 0 && !kills && !cancels);

    idle = true;
    char *idle_thread[] = {"kill", "2"};
    run(idle_thread, 2);
    assert(strcmp(output, "Cannot kill a system thread\n") == 0 && !kills && !cancels);
    char *force_idle[] = {"kill", "-9", "3"};
    run(force_idle, 3);
    assert(strcmp(output, "Cannot kill a system thread\n") == 0 && !kills && !cancels);

    idle = false;
    char *normal[] = {"kill", "4"};
    run(normal, 2);
    assert(cancels == 1 && !kills && strcmp(output, "Stop requested for thread 4\n") == 0);
    char *force[] = {"kill", "-9", "4"};
    run(force, 3);
    assert(cancels == 1 && kills == 1 && strcmp(output, "Killed thread 4\n") == 0);

    puts("kill tests passed");
    return 0;
}
