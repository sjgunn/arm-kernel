#include <stdlib.h>
#include "../../process.h"

static int main(int argc, char **argv)
{
    if (argc > 2)
    {
        process_printf("usage: help [process]\n");
        return EXIT_FAILURE;
    }

    // Started with `run help`, this is a background process, and what those
    // print is not shown
    if (process_id())
    {
        return EXIT_FAILURE;
    }

    if (argc == 1)
    {
        process_help();
    }

    else if (!process_describe(argv[1]))
    {
        console_printf("unknown command or process: %s\n", argv[1]);
    }

    return EXIT_SUCCESS;
}

const struct process app_help = {
    .name = "help",
    .help = "Lists the available processes, or describes one",
    .usage = "usage: help [process]\n",
    .shell = true,
    .entry = main,
};
