#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../process.h"
#include "../vfs/vfs.h"

const struct process app_vfshex;

static void dump(const uint8_t *data, size_t size)
{
    for (size_t offset = 0; offset < size; offset += 16)
    {
        char ascii[17];
        for (size_t i = 0; i < 16; i++)
        {
            uint8_t value = data[offset + i];
            ascii[i] = value >= 0x20 && value <= 0x7e ? (char)value : '.';
        }

        ascii[16] = '\0';
        process_printf("%04lx: %02x %02x %02x %02x %02x %02x %02x %02x  "
                       "%02x %02x %02x %02x %02x %02x %02x %02x  |%s|\n",
                       (unsigned long)offset,
                       (unsigned)data[offset], (unsigned)data[offset + 1],
                       (unsigned)data[offset + 2], (unsigned)data[offset + 3],
                       (unsigned)data[offset + 4], (unsigned)data[offset + 5],
                       (unsigned)data[offset + 6], (unsigned)data[offset + 7],
                       (unsigned)data[offset + 8], (unsigned)data[offset + 9],
                       (unsigned)data[offset + 10], (unsigned)data[offset + 11],
                       (unsigned)data[offset + 12], (unsigned)data[offset + 13],
                       (unsigned)data[offset + 14], (unsigned)data[offset + 15], ascii);
    }
}

static int main(int argc, char **argv)
{
    uint32_t sector;
    if (argc != 2 || !process_parse_int(argv[1], &sector))
    {
        process_print(app_vfshex.usage);
        return EXIT_FAILURE;
    }

    uint8_t data[512];
    enum vfs_status status = vfs_read_sector(sector, data);
    if (status != VFS_OK)
    {
        process_printf("vfshex: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    dump(data, sizeof data);
    return EXIT_SUCCESS;
}

const struct process app_vfshex = {
    .name = "vfshex",
    .help = "Display a mounted VFS sector in hexadecimal",
    .usage = "usage: vfshex <sector>\n",
    .entry = main,
};
