#include <stdio.h>
#include <stdlib.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_rm;

static int main(int argc, char **argv)
{
    if (argc != 2)
    {
        process_print(app_rm.usage);
        return EXIT_FAILURE;
    }

    enum vfs_status status = vfs_remove(argv[1]);
    if (status != VFS_OK)
    {
        process_printf("rm: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

const struct process app_rm = {
    .name = "rm",
    .help = "Remove an empty file or directory",
    .usage = "usage: rm <path>\n",
    .entry = main,
};
