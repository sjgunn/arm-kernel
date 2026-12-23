#include "../process.h"

#include <string.h>

static int main(int argc, char **argv)
{
    uint32_t period = 1000, limit = 0;

    if (argc > 3 || (argc > 1 && (!process_parse_int(argv[1], &period) || !period || period > 60000)) || (argc > 2 && !process_parse_int(argv[2], &limit)))
    {
        process_printf("usage: counter [period_ms 1-60000] [count; 0=forever]\n");
        return 0;
    }

    uint32_t n = 0, elapsed = 0;
    bool paused = false;
    for (;;)
    {
        if (process_cancelled())
        {
            return 0;
        }

        int ch;
        while ((ch = process_getchar()) != -1)
        {
            if (ch == -2)
            {
                process_print(app_counter.usage);
            }

            else if (ch == 'p')
            {
                paused = !paused;
            }

            else if (ch == 'r')
            {
                n = 0;
                elapsed = 0;
                process_print("counter reset\n");
            }
        }

        if (paused)
        {
            process_sleep(10);
            continue;
        }

        if (!elapsed)
        {
            process_printf("counter %lu\n", ++n);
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

        process_sleep(wait);
        elapsed += wait;
        if (elapsed == period)
        {
            elapsed = 0;
        }
    }

    return 0;
}

static void cleanup(void)
{
    if (process_cancelled())
    {
        process_print("counter stopped\n");
    }
}

const struct process app_counter = {
    .name = "counter",
    .help = "[period_ms] [count]: count; p pauses, r resets",
    .usage = "usage: counter [period_ms 1-60000] [count; 0=forever]\n  default: 1000 ms, forever; p pauses/resumes, r resets\n",
    .stack_size = 1024,
    .entry = main,
    .cleanup = cleanup,
};
