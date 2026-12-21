#include "apps.h"

static void help(struct app_context *context)
{
    if (context->argc > 2)
    {
        app_printf(context, "usage: help [app]\n");
        return;
    }

    // Started with `run help`, this is a background app, and what those
    // print is not shown
    if (context->session)
    {
        return;
    }

    if (context->argc == 1)
    {
        apps_help();
    }
    else if (!apps_describe(context->argv[1]))
    {
        console_printf("unknown command or app: %s\n", context->argv[1]);
    }
}

const struct app app_help = {
    .name = "help",
    .help = "[app]: list the apps, or describe one",
    .usage = "usage: help [app]\n",
    .shell = true,
    .entry = help,
};
