#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_mount;

static bool option(const char *text, const char *name)
{
    return strcmp(text, name) == 0;
}

static int main(int argc, char **argv)
{
    bool status_only = false, unmount = false;
    bool read = false, spi_type = false;
    uint32_t read_sector_number = 0;
    struct vfs_sd_config config = {
        .bus = UINT32_MAX,
        .sclk = UINT32_MAX,
        .mosi = UINT32_MAX,
        .miso = UINT32_MAX,
        .cs = UINT32_MAX,
        .baud = 1000000,
    };
    for (int i = 1; i < argc; i++)
    {
        if (option(argv[i], "--status") && argc == 2)
        {
            status_only = true;
            continue;
        }

        if (option(argv[i], "--unmount") && argc == 2)
        {
            unmount = true;
            continue;
        }

        if (option(argv[i], "--read") && i + 1 < argc &&
            process_parse_int(argv[++i], &read_sector_number))
        {
            read = true;
            continue;
        }

        if (option(argv[i], "--type") && i + 1 < argc)
        {
            spi_type = strcmp(argv[++i], "spi") == 0;
            if (!spi_type)
            {
                process_print(app_mount.usage);
                return EXIT_FAILURE;
            }

            continue;
        }

        uint32_t *number = NULL;
        if (option(argv[i], "--spi"))
        {
            number = &config.bus;
        }

        else if (option(argv[i], "--sclk") || option(argv[i], "--clk"))
        {
            number = &config.sclk;
        }

        else if (option(argv[i], "--mosi") || option(argv[i], "--din"))
        {
            number = &config.mosi;
        }

        else if (option(argv[i], "--miso") || option(argv[i], "--dout"))
        {
            number = &config.miso;
        }

        else if (option(argv[i], "--cs"))
        {
            number = &config.cs;
        }

        else if (option(argv[i], "--baud"))
        {
            number = &config.baud;
        }

        if (!number || i + 1 >= argc || !process_parse_int(argv[++i], number))
        {
            process_print(app_mount.usage);
            return EXIT_FAILURE;
        }
    }

    enum vfs_status status;
    if (status_only)
    {
        status = vfs_status();
        process_printf("mount: %s\n", vfs_status_text(status));
        return status == VFS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (unmount)
    {
        status = vfs_unmount();
        process_message(status == VFS_OK ? SEVERITY_NORMAL : SEVERITY_WARNING,
                        "mount: %s\n", vfs_status_text(status));
        return status == VFS_OK ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (read)
    {
        uint8_t sector[512];
        status = vfs_read_sector(read_sector_number, sector);
        if (status != VFS_OK)
        {
            process_printf("mount: %s\n", vfs_status_text(status));
            return EXIT_FAILURE;
        }

        process_printf("mount: sector %lu signature=%02x%02x\n",
                       (unsigned long)read_sector_number,
                       (unsigned)sector[510], (unsigned)sector[511]);
        return EXIT_SUCCESS;
    }

    if (!spi_type)
    {
        process_print(app_mount.usage);
        return EXIT_FAILURE;
    }

    process_print("mount: mounting SPI storage...\n");
    status = vfs_mount_sd_start(&config);
    if (status == VFS_PENDING)
    {
        process_print("mount: mount queued; use mount --status\n");
        return EXIT_SUCCESS;
    }

    process_printf("mount: %s\n", vfs_status_text(status));
    return EXIT_FAILURE;
}

const struct process app_mount = {
    .name = "mount",
    .help = "Mount storage into the VFS",
    .usage = "usage: mount --type spi --spi <0|1> --sclk <pin> --mosi <pin> --miso <pin> --cs <pin> [--baud <hz>]\n"
             "       mount --status | --unmount | --read <sector>\n",
    .singleton = true,
    .entry = main,
};
