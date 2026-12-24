#include <stdlib.h>
#include <string.h>
#include "../../process.h"

const struct process app_kill;

static int main(int argc, char **argv)
{
    uint32_t id = 0;

    bool force = argc == 3 && strcmp(argv[1], "-f") == 0;
    if ((argc != 2 && !force) || !process_parse_int(argv[force ? 2 : 1], &id))
    {
        process_printf(app_kill.usage);
        return EXIT_FAILURE;
    }

    if (kernel_process_service(id) || process_is_idle(id))
    {
        process_printf("Cannot kill a system process\n");
        return EXIT_FAILURE;
    }

    if (force ? process_kill(id) : process_cancel(id))
    {
        if (force)
        {
            process_printf("Killed process %lu\n", (unsigned long)id);
        }

        else
        {
            process_printf("Stop requested for process %lu\n", (unsigned long)id);
        }
    }

    else
    {
        process_printf("Process %lu not found\n", (unsigned long)id);
    }

    return EXIT_SUCCESS;
}

const struct process app_kill = {
    .name = "kill",
    .help = "Requests a process to be stopped; -f forces it to close",
    .usage = "usage: kill [-f] <pid>\n",
    .shell = true,
    .entry = main,
};
