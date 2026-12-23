#include "../process.h"
#include <stdlib.h>
#include <string.h>

static int main(int argc, char **argv)
{
    uint32_t id;
    bool force = argc == 3 && strcmp(argv[1], "-9") == 0;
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
    .help = "[-9] <pid>: request a stop; -9 forces it",
    .usage = "usage: kill [-9] <pid>\n",
    .shell = true,
    .entry = main,
};
