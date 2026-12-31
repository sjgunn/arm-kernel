#include "vfs.h"
#include "sd_spi.h"
#include "fat32/fat32.h"
#include "../arch.h"
#include "../kernel.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static struct
{
    bool mounted;
    bool pending;
    bool working;
    enum vfs_status result;
    struct vfs_sd_config config;
    char cwd[VFS_PATH_SIZE];
    uint32_t started;
} state = {
    .cwd = "/",
    .result = VFS_NOT_MOUNTED,
};

static uint32_t test_write_progress;

static enum vfs_status resolve_path(const char *input, char *output)
{
    if (!input || !input[0] || !output)
    {
        return VFS_INVALID;
    }

    char combined[2 * VFS_PATH_SIZE];
    if (input[0] == '/')
    {
        if (strlen(input) >= sizeof combined)
        {
            return VFS_INVALID;
        }

        strcpy(combined, input);
    }

    else
    {
        if (strlen(state.cwd) + 1 + strlen(input) >= sizeof combined)
        {
            return VFS_INVALID;
        }

        strcpy(combined, state.cwd);
        size_t length = strlen(combined);
        if (length > 1)
        {
            combined[length++] = '/';
        }

        strcpy(combined + length, input);
    }

    const char *part[64];
    size_t count = 0;
    char *cursor = combined + 1;
    while (*cursor)
    {
        while (*cursor == '/')
        {
            cursor++;
        }

        if (!*cursor)
        {
            break;
        }

        char *end = strchr(cursor, '/');
        if (end)
        {
            *end = '\0';
        }

        if (strcmp(cursor, ".") != 0)
        {
            if (strcmp(cursor, "..") == 0)
            {
                if (count)
                {
                    count--;
                }
            }

            else
            {
                if (count >= sizeof part / sizeof part[0])
                {
                    return VFS_INVALID;
                }

                part[count++] = cursor;
            }
        }

        if (!end)
        {
            break;
        }

        cursor = end + 1;
    }

    size_t used = 0;
    output[used++] = '/';
    output[used] = '\0';
    for (size_t i = 0; i < count; i++)
    {
        size_t length = strlen(part[i]);
        if (used + length + (i + 1 < count) >= VFS_PATH_SIZE)
        {
            return VFS_INVALID;
        }

        memcpy(output + used, part[i], length);
        used += length;
        if (i + 1 < count)
        {
            output[used++] = '/';
        }
    }

    output[used] = '\0';
    return VFS_OK;
}

enum vfs_status vfs_syscall(const struct vfs_access *access, enum vfs_operation operation, uintptr_t argument)
{
    if (operation == VFS_OP_TEST_PROGRESS)
    {
        return (enum vfs_status)__atomic_load_n(&test_write_progress, __ATOMIC_ACQUIRE);
    }

    if (operation == VFS_OP_STATUS)
    {
        if (__atomic_load_n(&state.mounted, __ATOMIC_ACQUIRE))
        {
            return VFS_OK;
        }

        enum vfs_status result = __atomic_load_n(&state.result, __ATOMIC_ACQUIRE);
        if ((result == VFS_PENDING || __atomic_load_n(&state.working, __ATOMIC_ACQUIRE)) &&
            (uint32_t)(kernel_ticks() - __atomic_load_n(&state.started, __ATOMIC_ACQUIRE)) >= 5000)
        {
            __atomic_store_n(&state.pending, false, __ATOMIC_RELEASE);
            __atomic_store_n(&state.result, VFS_TIMEOUT, __ATOMIC_RELEASE);
            return VFS_TIMEOUT;
        }

        return result;
    }

    if (operation == VFS_OP_UNMOUNT)
    {
        if (__atomic_load_n(&state.working, __ATOMIC_ACQUIRE))
        {
            return VFS_BUSY;
        }

        if (!__atomic_exchange_n(&state.mounted, false, __ATOMIC_ACQ_REL))
        {
            return VFS_NOT_MOUNTED;
        }

        fat32_unmount();
        sd_spi_unmount();
        __atomic_store_n(&state.result, VFS_NOT_MOUNTED, __ATOMIC_RELEASE);
        uint8_t mounted = 0;
        shared_publish_result("vfs:mounted", &mounted, sizeof mounted);
        kernel_message("vfs", SEVERITY_NORMAL, "unmounted");
        return VFS_OK;
    }

    if (operation == VFS_OP_READ_SECTOR)
    {
        if (!__atomic_load_n(&state.mounted, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&state.working, __ATOMIC_ACQUIRE))
        {
            return VFS_NOT_MOUNTED;
        }

        if (!argument || (access && (!access->readable ||
                                     !access->readable(access->context, argument, sizeof(struct vfs_sector_args)))))
        {
            return VFS_INVALID;
        }

        const struct vfs_sector_args *args = (const struct vfs_sector_args *)argument;
        if (!args->data || (access && (!access->writable || !access->writable(access->context,
                                                                              (uintptr_t)args->data, 512))))
        {
            return VFS_INVALID;
        }

        __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
        enum vfs_status result = sd_spi_read_sector(args->sector, args->data);
        __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        return result;
    }

    if (operation == VFS_OP_LIST)
    {
        if (!__atomic_load_n(&state.mounted, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&state.working, __ATOMIC_ACQUIRE))
        {
            return VFS_NOT_MOUNTED;
        }

        if (!argument || (access && (!access->readable ||
                                     !access->readable(access->context, argument, sizeof(struct vfs_list_args)))))
        {
            return VFS_INVALID;
        }

        const struct vfs_list_args *args = (const struct vfs_list_args *)argument;
        if (!args->path || !args->entries || !args->used || !args->total_size || !args->capacity ||
            (access && (!access->readable(access->context, (uintptr_t)args->path, 128) ||
                        !access->writable(access->context, (uintptr_t)args->entries,
                                          args->capacity * sizeof(struct vfs_dir_entry)) ||
                        !access->writable(access->context, (uintptr_t)args->used, sizeof(size_t)) ||
                        !access->writable(access->context, (uintptr_t)args->total_size, sizeof(uint64_t)))))
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path(args->path, path);
        if (result != VFS_OK)
        {
            return result;
        }

        __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
        result = fat32_list(path, args->entries, args->capacity, args->used, args->total_size);
        __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        return result;
    }

    if (operation == VFS_OP_READ_FILE)
    {
        if (!argument)
        {
            return VFS_INVALID;
        }

        const struct vfs_read_file_args *args = (const struct vfs_read_file_args *)argument;
        if ((access && (!access->readable ||
                        !access->readable(access->context, argument, sizeof *args))) ||
            !args->path || !args->output || !args->used ||
            (access && (!access->readable(access->context, (uintptr_t)args->path, VFS_PATH_SIZE) ||
                        !access->writable(access->context, (uintptr_t)args->output, args->capacity) ||
                        !access->writable(access->context, (uintptr_t)args->used, sizeof(size_t)))))
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path(args->path, path);
        if (result == VFS_OK)
        {
            __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
            result = fat32_read_at(path, args->offset, args->output, args->capacity, args->used);
            __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        }

        return result;
    }

    if (operation == VFS_OP_WRITE_FILE)
    {
        if (!argument)
        {
            return VFS_INVALID;
        }

        const struct vfs_write_file_args *args = (const struct vfs_write_file_args *)argument;
        if ((access && (!access->readable(access->context, argument, sizeof *args) ||
                        !access->readable(access->context, (uintptr_t)args->path, VFS_PATH_SIZE) ||
                        !access->readable(access->context, (uintptr_t)args->data, args->size))) ||
            !args->path || !args->data || !args->size)
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path(args->path, path);
        if (result == VFS_OK)
        {
            __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
            result = fat32_write_at(path, args->offset, args->data, args->size);
            __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        }

        return result;
    }

    if (operation == VFS_OP_TEST_WRITE)
    {
        if (!argument)
        {
            return VFS_INVALID;
        }

        const struct vfs_test_write_args *args = (const struct vfs_test_write_args *)argument;
        if ((access && (!access->readable(access->context, argument, sizeof *args) ||
                        !access->readable(access->context, (uintptr_t)args->path, VFS_PATH_SIZE))) ||
            !args->path || !args->size)
        {
            return VFS_INVALID;
        }

        static uint8_t data[65536];
        uint32_t written = 0, line = 1, column = 0;
        sd_spi_write_stats_reset();
        __atomic_store_n(&test_write_progress, 0, __ATOMIC_RELEASE);
        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path(args->path, path);
        while (result == VFS_OK && written < args->size)
        {
            size_t count = args->size - written < sizeof data ? args->size - written : sizeof data;
            static const char text[] = "The quick brown fox jumps over the lazy dog.\n";
            char prefix[10];
            for (size_t used = 0; used < count;)
            {
                snprintf(prefix, sizeof prefix, "%08lu ", (unsigned long)line);
                while (used < count)
                {
                    char value = column < 9 ? prefix[column] : text[column - 9];
                    data[used++] = (uint8_t)value;
                    column++;
                    if (value == '\n')
                    {
                        column = 0;
                        line++;
                        break;
                    }
                }
            }

            result = fat32_write_at(path, written, data, count);
            written += (uint32_t)count;
            __atomic_store_n(&test_write_progress, written, __ATOMIC_RELEASE);
        }

        return result;
    }

    if (operation == VFS_OP_CHDIR)
    {
        if (!argument || (access && (!access->readable ||
                                     !access->readable(access->context, argument, VFS_PATH_SIZE))))
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path((const char *)argument, path);
        bool directory = false;
        if (result == VFS_OK)
        {
            result = fat32_stat(path, &directory);
        }

        if (result == VFS_OK && directory)
        {
            strcpy(state.cwd, path);
            return VFS_OK;
        }

        return result == VFS_OK ? VFS_INVALID : result;
    }

    if (operation == VFS_OP_GETCWD)
    {
        if (!argument)
        {
            return VFS_INVALID;
        }

        const struct vfs_cwd_args *args = (const struct vfs_cwd_args *)argument;
        if (!args->output || !args->capacity || strlen(state.cwd) >= args->capacity ||
            (access && (!access->readable(access->context, argument, sizeof *args) ||
                        !access->writable(access->context, (uintptr_t)args->output, args->capacity))))
        {
            return VFS_INVALID;
        }

        memcpy(args->output, state.cwd, strlen(state.cwd) + 1);
        return VFS_OK;
    }

    if (operation == VFS_OP_TOUCH)
    {
        if (!argument || (access && (!access->readable ||
                                     !access->readable(access->context, argument, VFS_PATH_SIZE))))
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path((const char *)argument, path);
        if (result == VFS_OK)
        {
            __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
            result = fat32_touch(path);
            __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        }

        return result;
    }

    if (operation == VFS_OP_DISK_INFO)
    {
        if (!__atomic_load_n(&state.mounted, __ATOMIC_ACQUIRE) || !argument ||
            (access && (!access->writable ||
                        !access->writable(access->context, argument, sizeof(struct vfs_disk_info)))))
        {
            return VFS_NOT_MOUNTED;
        }

        struct vfs_disk_info *info = (struct vfs_disk_info *)argument;
        sd_spi_disk_info(info);
        fat32_disk_info(info);
        return VFS_OK;
    }

    if (operation == VFS_OP_WRITE_STATS)
    {
        if (!argument || (access && (!access->writable ||
                                     !access->writable(access->context, argument, sizeof(struct vfs_write_stats)))))
        {
            return VFS_INVALID;
        }

        sd_spi_write_stats((struct vfs_write_stats *)argument);
        return VFS_OK;
    }

    if (operation == VFS_OP_MKDIR || operation == VFS_OP_REMOVE)
    {
        if (!argument || (access && (!access->readable ||
                                     !access->readable(access->context, argument, VFS_PATH_SIZE))))
        {
            return VFS_INVALID;
        }

        char path[VFS_PATH_SIZE];
        enum vfs_status result = resolve_path((const char *)argument, path);
        if (result == VFS_OK)
        {
            __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
            result = operation == VFS_OP_MKDIR ? fat32_mkdir(path) : fat32_remove(path);
            __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
        }

        return result;
    }

    if (operation != VFS_OP_MOUNT || !argument)
    {
        return VFS_INVALID;
    }

    if (__atomic_load_n(&state.mounted, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&state.pending, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&state.working, __ATOMIC_ACQUIRE))
    {
        return VFS_BUSY;
    }

    if (access && (!access->readable ||
                   !access->readable(access->context, argument, sizeof(struct vfs_mount_args))))
    {
        return VFS_INVALID;
    }

    const struct vfs_mount_args *args = (const struct vfs_mount_args *)argument;
    if (!args->config || (access && (!access->readable ||
                                     !access->readable(access->context, (uintptr_t)args->config, sizeof state.config))))
    {
        return VFS_INVALID;
    }

    memcpy(&state.config, args->config, sizeof state.config);
    __atomic_store_n(&state.started, kernel_ticks(), __ATOMIC_RELEASE);
    __atomic_store_n(&state.result, VFS_PENDING, __ATOMIC_RELEASE);
    __atomic_store_n(&state.pending, true, __ATOMIC_RELEASE);
    return VFS_PENDING;
}

static enum vfs_status call(enum vfs_operation operation, uintptr_t argument)
{
    if (arch_privileged())
    {
        return vfs_syscall(NULL, operation, argument);
    }

    return (enum vfs_status)arch_syscall(KERNEL_SYSCALL_VFS, operation, argument, 0);
}

enum vfs_status vfs_mount_sd_start(const struct vfs_sd_config *config)
{
    struct vfs_mount_args args = {config};
    return call(VFS_OP_MOUNT, (uintptr_t)&args);
}

enum vfs_status vfs_status(void)
{
    return call(VFS_OP_STATUS, 0);
}

enum vfs_status vfs_unmount(void)
{
    return call(VFS_OP_UNMOUNT, 0);
}

enum vfs_status vfs_read_sector(uint32_t sector, void *data)
{
    struct vfs_sector_args args = {sector, data};
    return call(VFS_OP_READ_SECTOR, (uintptr_t)&args);
}

enum vfs_status vfs_list(const char *path, struct vfs_dir_entry *entries, size_t capacity,
                         size_t *used, uint64_t *total_size)
{
    struct vfs_list_args args = {path, entries, capacity, used, total_size};
    return call(VFS_OP_LIST, (uintptr_t)&args);
}

enum vfs_status vfs_read(const char *path, void *output, size_t capacity, size_t *used)
{
    return vfs_read_at(path, 0, output, capacity, used);
}

enum vfs_status vfs_read_at(const char *path, uint32_t offset, void *output, size_t capacity, size_t *used)
{
    struct vfs_read_file_args args = {path, output, capacity, used, offset};
    return call(VFS_OP_READ_FILE, (uintptr_t)&args);
}

enum vfs_status vfs_write(const char *path, const void *data, size_t size)
{
    return vfs_write_at(path, 0, data, size);
}

enum vfs_status vfs_write_at(const char *path, uint32_t offset, const void *data, size_t size)
{
    struct vfs_write_file_args args = {path, data, size, offset};
    return call(VFS_OP_WRITE_FILE, (uintptr_t)&args);
}

enum vfs_status vfs_test_write(const char *path, uint32_t size)
{
    struct vfs_test_write_args args = {path, size};
    return call(VFS_OP_TEST_WRITE, (uintptr_t)&args);
}

uint32_t vfs_test_write_progress(void)
{
    if (arch_privileged())
    {
        return __atomic_load_n(&test_write_progress, __ATOMIC_ACQUIRE);
    }

    return (uint32_t)arch_syscall(KERNEL_SYSCALL_VFS, VFS_OP_TEST_PROGRESS, 0, 0);
}

enum vfs_status vfs_chdir(const char *path)
{
    return call(VFS_OP_CHDIR, (uintptr_t)path);
}

enum vfs_status vfs_getcwd(char *output, size_t capacity)
{
    struct vfs_cwd_args args = {output, capacity};
    return call(VFS_OP_GETCWD, (uintptr_t)&args);
}

enum vfs_status vfs_touch(const char *path)
{
    return call(VFS_OP_TOUCH, (uintptr_t)path);
}

const char *vfs_status_text(enum vfs_status status)
{
    static const char *const names[] = {
        "ok",
        "invalid argument",
        "busy",
        "no media",
        "I/O error",
        "pending",
        "not mounted",
        "timed out",
        "not found",
    };
    return (unsigned)status < sizeof names / sizeof names[0] ? names[status] : "unknown error";
}

enum vfs_status vfs_disk_info(struct vfs_disk_info *info)
{
    return call(VFS_OP_DISK_INFO, (uintptr_t)info);
}

enum vfs_status vfs_write_stats(struct vfs_write_stats *stats)
{
    return call(VFS_OP_WRITE_STATS, (uintptr_t)stats);
}

enum vfs_status vfs_mkdir(const char *path)
{
    return call(VFS_OP_MKDIR, (uintptr_t)path);
}

enum vfs_status vfs_remove(const char *path)
{
    return call(VFS_OP_REMOVE, (uintptr_t)path);
}

void vfs_thread(void *arg)
{
    (void)arg;
    for (;;)
    {
        if (__atomic_load_n(&state.pending, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&state.result, __ATOMIC_ACQUIRE) == VFS_PENDING)
        {
            __atomic_store_n(&state.pending, false, __ATOMIC_RELEASE);
            __atomic_store_n(&state.working, true, __ATOMIC_RELEASE);
            enum vfs_status result = sd_spi_mount(&state.config);
            if (result == VFS_OK)
            {
                result = fat32_mount(sd_spi_read_sector, sd_spi_write_sector, sd_spi_write_sectors);
            }

            __atomic_store_n(&state.working, false, __ATOMIC_RELEASE);
            if (result == VFS_OK)
            {
                __atomic_store_n(&state.mounted, true, __ATOMIC_RELEASE);
                struct vfs_disk_info info;
                sd_spi_disk_info(&info);
                fat32_disk_info(&info);
                uint8_t mounted = 1;
                uint64_t size = info.bytes;
                shared_register_result("vfs:mounted", SHARED_TYPE_U8, 0);
                shared_publish_result("vfs:mounted", &mounted, sizeof mounted);
                shared_register_result("vfs:type", SHARED_TYPE_STRING, sizeof info.type);
                shared_publish_result("vfs:type", info.type, strlen(info.type));
                shared_register_result("vfs:size", SHARED_TYPE_U64, 0);
                shared_publish_result("vfs:size", &size, sizeof size);
                shared_register_result("vfs:serial", SHARED_TYPE_U32, 0);
                shared_publish_result("vfs:serial", &info.serial, sizeof info.serial);
                kernel_message("vfs", SEVERITY_NORMAL,
                               "mounted type=%s SPI%lu @ %lu hz "
                               "product=%s revision=%s manufacturer=%s serial=%08lx",
                               info.type, (unsigned long)state.config.bus,
                               (unsigned long)info.baud,
                               info.product, info.revision, info.manufacturer,
                               (unsigned long)info.serial);
                kernel_message("vfs", SEVERITY_NORMAL,
                               "disk sectors=%lu sector_size=%lu bytes=%llu partition=%s "
                               "partition_start=%lu partition_sectors=%lu",
                               (unsigned long)info.sectors, (unsigned long)info.sector_size,
                               (unsigned long long)info.bytes,
                               info.partition_present ? "present" : "none",
                               (unsigned long)info.partition_start,
                               (unsigned long)info.partition_sectors);
            }

            else
            {
                kernel_message("vfs", SEVERITY_WARNING, "mount failed: %s",
                               vfs_status_text(result));
            }

            __atomic_store_n(&state.result, result, __ATOMIC_RELEASE);
        }

        thread_sleep(10);
    }
}
