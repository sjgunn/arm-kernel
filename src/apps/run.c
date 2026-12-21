#include "apps.h"

static void run(struct app_context *context)
{
    if (context->argc < 2)
    {
        app_printf(context, "usage: run [--stack <128-65536>] <app> [args]\n");
        return;
    }

    size_t stack = 0;
    int consumed = apps_stack_args(context->argc - 1, context->argv + 1, &stack);
    if (consumed < 0 || context->argc < 2 + consumed)
    {
        app_printf(context, "usage: run [--stack <128-65536>] <app> [args]\n");
        return;
    }

    const char *name = context->argv[1 + consumed];
    bool from_console = !context->session;
    uint32_t id = apps_launch_sized(name, context->argc - 1 - consumed, context->argv + 1 + consumed, false, from_console, stack);
    if (id)
    {
        app_printf(context, "started %s (id %lu)\n", name, id);
    }
    else if (!from_console)
    {
        app_printf(context, "could not start %s\n", name);
    }
}

const struct app app_run = {
    .name = "run",
    .help = "[--stack bytes] <app> [args]: start in the background",
    .usage = "usage: run [--stack <128-65536>] <app> [args]\n",
    .shell = true,
    .entry = run,
};
