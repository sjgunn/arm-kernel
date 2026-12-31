#ifndef VFS_H
#define VFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VFS_PATH_SIZE 128

enum vfs_status
{
    VFS_OK,
    VFS_INVALID,
    VFS_BUSY,
    VFS_NO_MEDIA,
    VFS_IO,
    VFS_PENDING,
    VFS_NOT_MOUNTED,
    VFS_TIMEOUT,
    VFS_NOT_FOUND,
};

struct vfs_write_stats
{
    uint64_t total_busy_us;
    uint32_t max_busy_us;
    uint32_t busy_count;
    uint32_t multi_write_count;
};

enum vfs_operation
{
    VFS_OP_MOUNT,
    VFS_OP_STATUS,
    VFS_OP_UNMOUNT,
    VFS_OP_READ_SECTOR,
    VFS_OP_LIST,
    VFS_OP_READ_FILE,
    VFS_OP_CHDIR,
    VFS_OP_GETCWD,
    VFS_OP_TOUCH,
    VFS_OP_DISK_INFO,
    VFS_OP_WRITE_STATS,
    VFS_OP_MKDIR,
    VFS_OP_REMOVE,
    VFS_OP_WRITE_FILE,
    VFS_OP_TEST_WRITE,
    VFS_OP_TEST_PROGRESS,
};

struct vfs_sd_config
{
    uint32_t bus;
    uint32_t sclk;
    uint32_t mosi;
    uint32_t miso;
    uint32_t cs;
    uint32_t baud;
};

struct vfs_disk_info
{
    uint32_t sectors;
    uint32_t sector_size;
    uint32_t serial;
    uint64_t bytes;
    char type[8];
    char manufacturer[32];
    char product[8];
    char revision[8];
    uint32_t baud;
    uint32_t requested_baud;
    uint8_t partition_type;
    uint32_t disk_signature;
    uint32_t partition_start;
    uint32_t partition_sectors;
    bool partition_present;
};

struct vfs_access
{
    const void *context;
    bool (*readable)(const void *context, uintptr_t address, size_t size);
    bool (*writable)(const void *context, uintptr_t address, size_t size);
};

struct vfs_mount_args
{
    const struct vfs_sd_config *config;
};

struct vfs_sector_args
{
    uint32_t sector;
    void *data;
};

struct vfs_list_args
{
    const char *path;
    struct vfs_dir_entry *entries;
    size_t capacity;
    size_t *used;
    uint64_t *total_size;
};

struct vfs_dir_entry
{
    char name[13];
    uint32_t size;
    uint16_t attributes;
    uint16_t created_date;
    uint16_t created_time;
    uint16_t modified_date;
    uint16_t modified_time;
};

struct vfs_read_file_args
{
    const char *path;
    void *output;
    size_t capacity;
    size_t *used;
    uint32_t offset;
};

struct vfs_write_file_args
{
    const char *path;
    const void *data;
    size_t size;
    uint32_t offset;
};

struct vfs_test_write_args
{
    const char *path;
    uint32_t size;
};

struct vfs_cwd_args
{
    char *output;
    size_t capacity;
};

void vfs_thread(void *arg);
enum vfs_status vfs_syscall(const struct vfs_access *access, enum vfs_operation operation, uintptr_t argument);
enum vfs_status vfs_mount_sd_start(const struct vfs_sd_config *config);
enum vfs_status vfs_status(void);
enum vfs_status vfs_unmount(void);
enum vfs_status vfs_read_sector(uint32_t sector, void *data);
enum vfs_status vfs_list(const char *path, struct vfs_dir_entry *entries, size_t capacity,
                         size_t *used, uint64_t *total_size);
enum vfs_status vfs_read(const char *path, void *output, size_t capacity, size_t *used);
enum vfs_status vfs_read_at(const char *path, uint32_t offset, void *output, size_t capacity, size_t *used);
enum vfs_status vfs_write(const char *path, const void *data, size_t size);
enum vfs_status vfs_write_at(const char *path, uint32_t offset, const void *data, size_t size);
enum vfs_status vfs_test_write(const char *path, uint32_t size);
uint32_t vfs_test_write_progress(void);
enum vfs_status vfs_chdir(const char *path);
enum vfs_status vfs_getcwd(char *output, size_t capacity);
enum vfs_status vfs_touch(const char *path);
enum vfs_status vfs_disk_info(struct vfs_disk_info *info);
enum vfs_status vfs_write_stats(struct vfs_write_stats *stats);
enum vfs_status vfs_mkdir(const char *path);
enum vfs_status vfs_remove(const char *path);
const char *vfs_status_text(enum vfs_status status);

#endif
