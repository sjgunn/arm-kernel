#ifndef SD_SPI_H
#define SD_SPI_H

#include "vfs.h"

enum vfs_status sd_spi_mount(const struct vfs_sd_config *config);
enum vfs_status sd_spi_read_sector(uint32_t sector, void *data);
enum vfs_status sd_spi_write_sector(uint32_t sector, const void *data);
enum vfs_status sd_spi_write_sectors(uint32_t sector, const void *data, size_t count);
void sd_spi_disk_info(struct vfs_disk_info *info);
void sd_spi_write_stats_reset(void);
void sd_spi_write_stats(struct vfs_write_stats *stats);
void sd_spi_unmount(void);

#endif
