#include <stdio.h>
#include <stdlib.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_cat;

static int main(int argc, char **argv)
{
    if (argc != 2)
    {
        process_print(app_cat.usage);
        return EXIT_FAILURE;
    }

    char data[257];
    uint32_t offset = 0;
    bool newline = true;
    for (;;)
    {
        size_t used = 0;
        enum vfs_status status = vfs_read_at(argv[1], offset, data, sizeof data - 1, &used);
        if (status != VFS_OK)
        {
            process_printf("cat: %s\n", vfs_status_text(status));
            return EXIT_FAILURE;
        }

        if (!used)
        {
            break;
        }

        data[used] = '\0';
        process_print(data);
        newline = data[used - 1] == '\n';
        offset += (uint32_t)used;
    }

    if (!newline)
    {
        process_print("\n");
    }

    return EXIT_SUCCESS;
}

const struct process app_cat = {
    .name = "cat",
    .help = "Print a VFS file",
    .usage = "usage: cat <path>\n",
    .entry = main,
};
