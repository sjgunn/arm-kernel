#ifndef FAT32_H
#define FAT32_H

#include "../vfs.h"

typedef enum vfs_status (*fat32_read_sector_t)(uint32_t sector, void *data);
typedef enum vfs_status (*fat32_write_sector_t)(uint32_t sector, const void *data);
typedef enum vfs_status (*fat32_write_sectors_t)(uint32_t sector, const void *data, size_t count);

enum vfs_status fat32_mount(fat32_read_sector_t read_sector, fat32_write_sector_t write_sector,
                            fat32_write_sectors_t write_sectors);
enum vfs_status fat32_list(const char *path, struct vfs_dir_entry *entries, size_t capacity, size_t *used, uint64_t *total_size);
enum vfs_status fat32_read(const char *path, void *output, size_t capacity, size_t *used);
enum vfs_status fat32_read_at(const char *path, uint32_t offset, void *output, size_t capacity, size_t *used);
enum vfs_status fat32_stat(const char *path, bool *directory);
enum vfs_status fat32_touch(const char *path);
enum vfs_status fat32_mkdir(const char *path);
enum vfs_status fat32_remove(const char *path);
enum vfs_status fat32_write_at(const char *path, uint32_t offset, const void *data, size_t size);
void fat32_unmount(void);
void fat32_disk_info(struct vfs_disk_info *info);

#endif
