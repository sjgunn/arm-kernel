#include "../process.h"
#include <stdlib.h>

static int main(int argc, char **argv)
{
    uint32_t id;
    if (argc != 2 || !process_parse_int(argv[1], &id))
    {
        process_printf(app_attach.usage);
        return EXIT_FAILURE;
    }

    // Only the console thread has the keys to hand over. Started with
    // `run attach`, this is a background process and has none.
    if (process_id())
    {
        return EXIT_FAILURE;
    }

    if (process_attach(id))
    {
        process_printf("attached to process %lu; Ctrl-C detaches\n", (unsigned long)id);
    }

    else
    {
        process_printf("Process %lu is not a running process\n", (unsigned long)id);
    }

    return EXIT_SUCCESS;
}

const struct process app_attach = {
    .name = "attach",
    .help = "<pid>: bring a background process to the foreground",
    .usage = "usage: attach <pid>\n  shows the process's output and gives it the keys, as if started in the foreground\n",
    .shell = true,
    .entry = main,
};
