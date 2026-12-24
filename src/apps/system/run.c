#include <stdlib.h>
#include "../../process.h"

const struct process app_run;

static int main(int argc, char **argv)
{
    if (argc < 2)
    {
        process_printf(app_run.usage);
        return EXIT_FAILURE;
    }

    size_t stack = 0;
    int consumed = process_stack_args(argc - 1, argv + 1, &stack);
    if (consumed < 0 || argc < 2 + consumed)
    {
        process_printf(app_run.usage);
        return EXIT_FAILURE;
    }

    const char *name = argv[1 + consumed];
    bool from_console = !process_id();
    uint32_t id = process_launch_sized(name, argc - 1 - consumed, argv + 1 + consumed, false, from_console, stack);
    if (id)
    {
        char arguments[CONSOLE_LINE_SIZE + sizeof "args "];
        process_format_args(argc - 1 - consumed, argv + 1 + consumed, arguments, sizeof arguments);
        process_printf("started %s (pid %lu) with %s\n", name, (unsigned long)id, arguments);
    }

    else if (!from_console)
    {
        process_printf("could not start %s\n", name);
    }

    return EXIT_SUCCESS;
}

const struct process app_run = {
    .name = "run",
    .help = "Starts a process running in the background",
    .usage = "usage: run [--stack <bytes>] <process> [args]\n",
    .shell = true,
    .entry = main,
};
