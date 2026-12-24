#include <stdlib.h>
#include <string.h>
#include "../../process.h"

const struct process app_watch;

static int main(int argc, char **argv)
{
    uint32_t period = 1000;
    int target = 1;

    if (argc > 1 && strcmp(argv[1], "-n") == 0)
    {
        if (argc < 4 || !process_parse_int(argv[2], &period) || period > INT32_MAX)
        {
            process_print(app_watch.usage);
            return EXIT_FAILURE;
        }

        target = 3;
    }

    else if (argc > 1 && strncmp(argv[1], "-n", 2) == 0)
    {
        if (!process_parse_int(argv[1] + 2, &period) || period > INT32_MAX || argc < 3)
        {
            process_print(app_watch.usage);
            return EXIT_FAILURE;
        }

        target = 2;
    }

    if (target >= argc || strcmp(argv[target], "watch") == 0)
    {
        process_print(app_watch.usage);
        return EXIT_FAILURE;
    }

    if (!process_known(argv[target]))
    {
        process_printf("watch: unknown process: %s\n", argv[target]);
        return EXIT_FAILURE;
    }

    bool first = true;
    while (!process_cancelled())
    {
        process_print_begin();
        process_print("\x1b[?2026h");
        if (first)
        {
            process_print("\x1b[2J");
            first = false;
        }

        process_print("\x1b[H");
        int result = 0;
        process_invoke(argv[target], argc - target, argv + target, &result);
        process_print("\x1b[J\x1b[?2026l\x1b[0m");
        process_print_end();
        process_sleep(period);
    }

    return EXIT_SUCCESS;
}

const struct process app_watch = {
    .name = "watch",
    .help = "Runs a process periodically, outputting its console stream in a clear terminal",
    .usage = "usage: watch [-n milliseconds] <process> [args]\n",
    .entry = main,
};
