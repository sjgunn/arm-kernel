#include <stdio.h>
#include <stdlib.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_mkdir;

static int main(int argc, char **argv)
{
    if (argc != 2)
    {
        process_print(app_mkdir.usage);
        return EXIT_FAILURE;
    }

    enum vfs_status status = vfs_mkdir(argv[1]);
    if (status != VFS_OK)
    {
        process_printf("mkdir: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}

const struct process app_mkdir = {
    .name = "mkdir",
    .help = "Create a FAT32 directory",
    .usage = "usage: mkdir <path>\n",
    .entry = main,
};
