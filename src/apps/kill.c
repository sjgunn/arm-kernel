#include "apps.h"

#include <string.h>

static void kill_app(struct app_context *context)
{
    uint32_t id;
    bool force = context->argc == 3 && strcmp(context->argv[1], "-9") == 0;
    if ((context->argc != 2 && !force) || !app_parse_int(context->argv[force ? 2 : 1], &id))
    {
        app_printf(context, app_kill_command.usage);
        return;
    }

    if (id == 1 || app_thread_idle(id))
    {
        app_printf(context, "Cannot kill a system thread\n");
        return;
    }

    if (force ? app_kill(id) : app_cancel(id))
    {
        if (force)
        {
            app_printf(context, "Killed thread %lu\n", id);
        }
        else
        {
            app_printf(context, "Stop requested for thread %lu\n", id);
        }
    }
    else
    {
        app_printf(context, "Thread %lu not found\n", id);
    }
}

const struct app app_kill_command = {
    .name = "kill",
    .help = "[-9] <tid>: request a stop; -9 forces it",
    .usage = "usage: kill [-9] <tid>\n",
    .shell = true,
    .entry = kill_app,
};
