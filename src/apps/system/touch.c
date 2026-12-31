#include <stdio.h>
#include <stdlib.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_touch;

static int main(int argc, char **argv)
{
    if (argc != 2)
    {
        process_print(app_touch.usage);
        return EXIT_FAILURE;
    }

    enum vfs_status status = vfs_touch(argv[1]);
    if (status != VFS_OK)
    {
        process_printf("touch: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

const struct process app_touch = {
    .name = "touch",
    .help = "Create an empty FAT32 file",
    .usage = "usage: touch <path>\n",
    .entry = main,
};
