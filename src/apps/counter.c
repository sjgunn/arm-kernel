#include "apps.h"

#include <string.h>

static void counter(struct app_context *context)
{
    uint32_t period = 1000, limit = 0;

    if (context->argc > 3 || (context->argc > 1 && (!app_parse_int(context->argv[1], &period) || !period || period > 60000)) || (context->argc > 2 && !app_parse_int(context->argv[2], &limit)))
    {
        app_printf(context, "usage: counter [period_ms 1-60000] [count; 0=forever]\n");
        return;
    }

    uint32_t n = 0, elapsed = 0;
    bool paused = false;
    for (;;)
    {
        if (app_cancelled(context))
            return;
        int ch;
        while ((ch = app_getchar(context)) != -1)
        {
            if (ch == -2)
            {
                app_printf(context, "counter: input overflow\n");
            }
            else if (ch == 'p')
            {
                paused = !paused;
            }
            else if (ch == 'r')
            {
                n = 0;
                elapsed = 0;
                app_printf(context, "counter reset\n");
            }
        }

        if (paused)
        {
            app_sleep(context, 10);
            continue;
        }

        if (!elapsed)
        {
            app_printf(context, "counter %lu\n", ++n);
            if (limit && n == limit)
            {
                break;
            }
        }

        uint32_t wait = period - elapsed;
        if (wait > 10)
        {
            wait = 10;
        }

        app_sleep(context, wait);
        elapsed += wait;
        if (elapsed == period)
        {
            elapsed = 0;
        }
    }
}

static void cleanup(struct app_context *context)
{
    if (app_cancelled(context))
        app_printf(context, "counter stopped\n");
}

const struct app app_counter = {
    .name = "counter",
    .help = "[period_ms] [count]: count; p pauses, r resets",
    .usage = "usage: counter [period_ms 1-60000] [count; 0=forever]\n  default: 1000 ms, forever; p pauses/resumes, r resets\n",
    .stack_size = 2048,
    .entry = counter,
    .cleanup = cleanup,
};
