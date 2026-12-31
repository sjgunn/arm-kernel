#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_hexdump;

static void dump(const uint8_t *data, size_t size, uint32_t base)
{
    for (size_t offset = 0; offset < size; offset += 16)
    {
        char ascii[17] = {0};
        size_t count = size - offset < 16 ? size - offset : 16;
        for (size_t i = 0; i < count; i++)
        {
            ascii[i] = data[offset + i] >= 0x20 && data[offset + i] <= 0x7e ?
                       (char)data[offset + i] : '.';
        }

        process_printf("%08lx:", (unsigned long)(base + offset));
        for (size_t i = 0; i < 16; i++)
        {
            if (i < count)
            {
                process_printf(" %02x", (unsigned)data[offset + i]);
            }

            else
            {
                process_print("   ");
            }
        }

        process_printf("  |%-16s|\n", ascii);
    }
}

static int main(int argc, char **argv)
{
    if (argc != 2)
    {
        process_print(app_hexdump.usage);
        return EXIT_FAILURE;
    }

    uint8_t data[512];
    uint32_t offset = 0;
    for (;;)
    {
        size_t used = 0;
        enum vfs_status status = vfs_read_at(argv[1], offset, data, sizeof data, &used);
        if (status != VFS_OK)
        {
            process_printf("hexdump: %s\n", vfs_status_text(status));
            return EXIT_FAILURE;
        }

        if (!used)
        {
            break;
        }

        dump(data, used, offset);
        offset += (uint32_t)used;
    }

    return EXIT_SUCCESS;
}

const struct process app_hexdump = {
    .name = "hexdump",
    .help = "Display a VFS file in hexadecimal",
    .usage = "usage: hexdump <path>\n",
    .entry = main,
};
