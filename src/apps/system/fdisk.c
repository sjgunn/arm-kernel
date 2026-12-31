#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

#define FDISK_WIDTH 128

const struct process app_fdisk;

static const char *partition_type(uint8_t type)
{
    switch (type)
    {
    case 0x01:
        return "FAT12";

    case 0x04:
    case 0x06:
        return "FAT16";

    case 0x0b:
    case 0x0c:
        return "W95 FAT32";

    case 0x07:
        return "NTFS/exFAT";

    case 0x83:
        return "Linux filesystem";

    case 0x82:
        return "Linux swap";

    case 0xee:
        return "GPT protective";

    case 0xef:
        return "EFI System";

    default:
        return "Unknown";
    }
}

static void human_size(uint64_t bytes, char *output, size_t capacity)
{
    static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    unsigned unit = 0;
    uint64_t whole = bytes;
    while (whole >= 1024 && unit < sizeof units / sizeof units[0] - 1)
    {
        whole /= 1024;
        unit++;
    }

    if (unit == 0)
    {
        snprintf(output, capacity, "%lu %s", (unsigned long)bytes, units[unit]);
        return;
    }

    uint64_t divisor = 1ull << (unit * 10);
    uint64_t tenths = (bytes * 10 + divisor / 2) / divisor;
    snprintf(output, capacity, "%lu.%lu %s",
             (unsigned long)(tenths / 10), (unsigned long)(tenths % 10), units[unit]);
}

static void row(const char *text)
{
    process_printf(FRAME "║ " RESET "%-*s" FRAME "║\n",
                   FDISK_WIDTH - 3, text);
}

static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_print(app_fdisk.usage);
        return EXIT_FAILURE;
    }

    struct vfs_disk_info info;
    enum vfs_status status = vfs_disk_info(&info);
    if (status != VFS_OK)
    {
        process_printf("fdisk: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    char line[FDISK_WIDTH];
    char capacity[24];
    human_size(info.bytes, capacity, sizeof capacity);

    process_print_begin();
    process_print(FRAME "╔══════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════╗\n");
    snprintf(line, sizeof line, "Disk /sd: %s, %llu bytes, %lu sectors",
             capacity, (unsigned long long)info.bytes, (unsigned long)info.sectors);
    row(line);
    snprintf(line, sizeof line, "Disk model: %s %s rev %s, serial %08lx",
             info.product, info.manufacturer, info.revision, (unsigned long)info.serial);
    row(line);
    snprintf(line, sizeof line, "Units: sectors of 1 * %lu = %lu bytes",
             (unsigned long)info.sector_size, (unsigned long)info.sector_size);
    row(line);
    snprintf(line, sizeof line, "Sector size (logical/physical): %lu bytes / %lu bytes",
             (unsigned long)info.sector_size, (unsigned long)info.sector_size);
    row(line);
    snprintf(line, sizeof line, "I/O size (minimum/optimal): %lu bytes / %lu bytes",
             (unsigned long)info.sector_size, (unsigned long)info.sector_size);
    row(line);
    snprintf(line, sizeof line, "Disklabel type: mbr");
    row(line);
    snprintf(line, sizeof line, "Disk identifier: 0x%08lx", (unsigned long)info.disk_signature);
    row(line);
    process_print(FRAME "╠══════════════╤══════════════╤══════════════╤══════════════╤══════════════╤═════════════════════════════════════════════════╣\n");
    process_print(FRAME "║ DEVICE       │ START        │ END          │ SECTORS      │ SIZE         │ TYPE                                            ║\n");
    process_print(FRAME "╟──────────────┼──────────────┼──────────────┼──────────────┼──────────────┼─────────────────────────────────────────────────╢\n");
    if (info.partition_present)
    {
        uint32_t end = info.partition_start + info.partition_sectors - 1;
        human_size((uint64_t)info.partition_sectors * info.sector_size, capacity, sizeof capacity);
        process_printf(FRAME "║ " RESET "%-12s " FRAME "│ " RESET "%12lu " FRAME "│ " RESET "%12lu "
                       FRAME "│ " RESET "%12lu " FRAME "│ " RESET "%12s " FRAME "│ " RESET "%-47s "
                       FRAME "║\n",
                       "/sd1", (unsigned long)info.partition_start, (unsigned long)end,
                       (unsigned long)info.partition_sectors, capacity,
                       partition_type(info.partition_type));
    }

    process_print(FRAME "╚══════════════╧══════════════╧══════════════╧══════════════╧══════════════╧═════════════════════════════════════════════════╝" RESET "\n");
    process_print_end();
    return EXIT_SUCCESS;
}

const struct process app_fdisk = {
    .name = "fdisk",
    .help = "Display VFS disk and partition information",
    .usage = "usage: fdisk\n",
    .entry = main,
};
