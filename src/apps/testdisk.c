#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../process.h"
#include "../vfs/vfs.h"

const struct process app_testdisk;

struct write_job
{
    const char *path;
    uint32_t size;
    enum vfs_status status;
    bool done;
};

static void write_worker(void *arg)
{
    struct write_job *job = arg;
    job->status = vfs_test_write(job->path, job->size);
    __atomic_store_n(&job->done, true, __ATOMIC_RELEASE);
}

static int main(int argc, char **argv)
{
    const char *path = "TESTDISK.TXT";
    uint32_t size = 4096;
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--file") == 0 && i + 1 < argc)
        {
            path = argv[++i];
        }

        else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc &&
                 process_parse_int(argv[++i], &size) && size)
        {
        }

        else
        {
            process_print(app_testdisk.usage);
            return EXIT_FAILURE;
        }
    }

    enum vfs_status status = vfs_touch(path);
    if (status != VFS_OK)
    {
        process_printf("testdisk: touch %s: %s\n", path, vfs_status_text(status));
        return EXIT_FAILURE;
    }

    uint32_t start = kernel_ticks();
    struct write_job *job = kernel_malloc(sizeof *job);
    if (!job)
    {
        process_print("testdisk: out of memory\n");
        return EXIT_FAILURE;
    }

    *job = (struct write_job){.path = path, .size = size};
    if (!thread_spawn("testdisk-write", write_worker, job, 1024))
    {
        kernel_free(job);
        process_print("testdisk: could not start writer\n");
        return EXIT_FAILURE;
    }

    uint32_t report = 0;
    while (!__atomic_load_n(&job->done, __ATOMIC_ACQUIRE))
    {
        uint32_t current = vfs_test_write_progress();
        if (current - report >= 65536)
        {
            report = current;
            process_printf("testdisk: %lu KiB, %lu ms\n",
                           (unsigned long)(report / 1024),
                           (unsigned long)((uint32_t)(kernel_ticks() - start) * KERNEL_TICK_MS));
        }

        process_sleep(10);
    }

    if (job->status != VFS_OK)
    {
        enum vfs_status result = job->status;
        kernel_free(job);
        process_printf("testdisk: %s\n", vfs_status_text(result));
        return EXIT_FAILURE;
    }

    kernel_free(job);
    process_printf("testdisk: wrote %lu bytes to %s in %lu ms\n",
                   (unsigned long)size, path,
                   (unsigned long)((uint32_t)(kernel_ticks() - start) * KERNEL_TICK_MS));
    struct vfs_write_stats stats;
    if (vfs_write_stats(&stats) == VFS_OK)
    {
        process_printf("SD write: busy=%llu ms max=%lu ms operations=%lu multi=%lu\n",
                       (unsigned long long)(stats.total_busy_us / 1000),
                       (unsigned long)(stats.max_busy_us / 1000),
                       (unsigned long)stats.busy_count,
                       (unsigned long)stats.multi_write_count);
    }

    return EXIT_SUCCESS;
}

const struct process app_testdisk = {
    .name = "testdisk",
    .help = "Create a deterministic disk test file",
    .usage = "usage: testdisk [--size <bytes>] [--file <path>]\n",
    .entry = main,
};
