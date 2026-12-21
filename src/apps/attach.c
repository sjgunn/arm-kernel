#include "apps.h"

static void attach(struct app_context *context)
{
    uint32_t id;
    if (context->argc != 2 || !app_parse_int(context->argv[1], &id))
    {
        app_printf(context, "usage: attach <tid>\n");
        return;
    }

    // Only the console thread has the keys to hand over. Started with
    // `run attach`, this is a background app and has none.
    if (context->session)
    {
        return;
    }

    if (apps_attach(id))
    {
        app_printf(context, "attached to thread %lu; Ctrl-C detaches\n", (unsigned long)id);
    }
    else
    {
        app_printf(context, "Thread %lu is not a running app\n", (unsigned long)id);
    }
}

const struct app app_attach = {
    .name = "attach",
    .help = "<tid>: bring a background app to the foreground",
    .usage = "usage: attach <tid>\n  shows the app's output and gives it the keys, as if started in the foreground\n",
    .shell = true,
    .entry = attach,
};
