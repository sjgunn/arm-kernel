#include <stdio.h>
#include <stdlib.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_cd;

static int main(int argc, char **argv)
{
    if (argc > 2)
    {
        process_print(app_cd.usage);
        return EXIT_FAILURE;
    }

    const char *path = argc == 2 ? argv[1] : "/";
    enum vfs_status status = vfs_chdir(path);
    if (status != VFS_OK)
    {
        process_printf("cd: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    char cwd[VFS_PATH_SIZE];
    status = vfs_getcwd(cwd, sizeof cwd);
    if (status == VFS_OK)
    {
        process_printf("%s\n", cwd);
    }

    return EXIT_SUCCESS;
}

const struct process app_cd = {
    .name = "cd",
    .help = "Change the current VFS directory",
    .usage = "usage: cd [path]\n",
    .entry = main,
};
