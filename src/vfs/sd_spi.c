#include "sd_spi.h"
#include "../kernel.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct vfs_sd_config config;
static bool mounted, high_capacity;
static struct vfs_disk_info disk;
static struct vfs_write_stats write_stats;

void sd_spi_write_stats_reset(void)
{
    memset(&write_stats, 0, sizeof write_stats);
}

void sd_spi_write_stats(struct vfs_write_stats *stats)
{
    if (stats)
    {
        *stats = write_stats;
    }
}

static void cid_decode(const uint8_t *cid)
{
    disk.serial = ((uint32_t)cid[9] << 24) | ((uint32_t)cid[10] << 16) |
                  ((uint32_t)cid[11] << 8) | cid[12];
    snprintf(disk.manufacturer, sizeof disk.manufacturer, "%02x/%c%c",
             (unsigned)cid[0], (char)cid[1], (char)cid[2]);
    memcpy(disk.product, cid + 3, 5);
    disk.product[5] = '\0';
    snprintf(disk.revision, sizeof disk.revision, "%u.%u", cid[8] >> 4, cid[8] & 15);
}

static bool csd_capacity(const uint8_t *csd)
{
    unsigned version = csd[0] >> 6;
    if (version == 1)
    {
        uint32_t c_size = ((uint32_t)(csd[7] & 0x3f) << 16) |
                          ((uint32_t)csd[8] << 8) | csd[9];
        disk.sectors = (c_size + 1) * 1024;
        return true;
    }

    if (version != 0)
    {
        return false;
    }

    unsigned read_bl = csd[5] & 15;
    unsigned c_mult = ((csd[9] & 3) << 1) | (csd[10] >> 7);
    uint32_t c_size = ((uint32_t)(csd[6] & 3) << 10) |
                      ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
    unsigned shift = read_bl + c_mult + 2;
    if (shift < 9 || shift > 31)
    {
        return false;
    }

    disk.sectors = (c_size + 1) << (shift - 9);
    return true;
}

static bool pin_valid(uint32_t bus, uint32_t pin, uint32_t role)
{
    return pin < NUM_BANK0_GPIOS && ((pin / 8) & 1u) == bus && pin % 4 == role;
}

static spi_inst_t *instance(void)
{
    return config.bus == 0 ? spi0 : spi1;
}

static uint8_t crc7(uint8_t number, uint32_t argument)
{
    uint8_t bytes[] = {number | 0x40, argument >> 24, argument >> 16, argument >> 8, argument};
    uint8_t crc = 0;
    for (unsigned i = 0; i < sizeof bytes; i++)
    {
        for (int bit = 7; bit >= 0; bit--)
        {
            bool feedback = ((bytes[i] >> bit) & 1) ^ ((crc >> 6) & 1);
            crc = (uint8_t)((crc << 1) & 0x7f);
            if (feedback)
            {
                crc ^= 0x09;
            }
        }
    }

    return (uint8_t)((crc << 1) | 1);
}

static uint8_t transfer(uint8_t value)
{
    uint8_t result = 0xff;
    spi_write_read_blocking(instance(), &value, &result, 1);
    return result;
}

static uint8_t command(uint8_t number, uint32_t argument, uint8_t crc)
{
    transfer(0xff);
    if (crc == 0xff)
    {
        crc = crc7(number, argument);
    }

    uint8_t request[] = {number | 0x40, argument >> 24, argument >> 16, argument >> 8,
                         argument, crc};
    spi_write_blocking(instance(), request, sizeof request);
    for (unsigned i = 0; i < 10; i++)
    {
        uint8_t response = transfer(0xff);
        if (!(response & 0x80))
        {
            return response;
        }
    }

    return 0xff;
}

static void select_card(bool selected)
{
    gpio_put(config.cs, !selected);
}

static bool read_bytes(uint8_t *out, size_t count)
{
    uint8_t clocks[512];
    memset(clocks, 0xff, count);
    spi_write_read_blocking(instance(), clocks, out, count);
    return true;
}

static bool data_token(void)
{
    uint32_t start = kernel_ticks();
    while ((uint32_t)(kernel_ticks() - start) < 200)
    {
        uint8_t value = transfer(0xff);
        if (value == 0xfe)
        {
            return true;
        }

        if (value != 0xff && value != 0x00)
        {
            return false;
        }
    }

    return false;
}

enum vfs_status sd_spi_mount(const struct vfs_sd_config *value)
{
    if (!value || value->bus > 1 || !pin_valid(value->bus, value->mosi, 3) ||
        !pin_valid(value->bus, value->miso, 0) || !pin_valid(value->bus, value->sclk, 2) ||
        value->cs >= NUM_BANK0_GPIOS || value->cs == value->mosi || value->cs == value->miso ||
        value->cs == value->sclk || value->baud < 400000 || value->baud > 25000000)
    {
        return VFS_INVALID;
    }

    config = *value;
    memset(&disk, 0, sizeof disk);
    disk.sector_size = 512;
    mounted = false;
    high_capacity = false;
    if (!kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
    {
        return VFS_BUSY;
    }

    if (!kernel_spi_init(config.bus, 400000))
    {
        kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
        return VFS_IO;
    }

    kernel_gpio_set_function(config.mosi, GPIO_FUNC_SPI);
    kernel_gpio_set_function(config.miso, GPIO_FUNC_SPI);
    kernel_gpio_set_function(config.sclk, GPIO_FUNC_SPI);
    kernel_gpio_init(config.cs);
    gpio_set_dir(config.cs, GPIO_OUT);
    gpio_put(config.cs, 1);
    spi_set_format(instance(), 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    uint8_t response = 0xff;
    static const uint32_t speeds[] = {400000, 250000, 100000};
    for (unsigned speed = 0; speed < sizeof speeds / sizeof speeds[0] && response != 1; speed++)
    {
        if (!kernel_spi_set_baudrate(config.bus, speeds[speed]))
        {
            continue;
        }

        for (unsigned attempt = 0; attempt < 3 && response != 1; attempt++)
        {
            select_card(false);
            for (unsigned i = 0; i < 10; i++)
            {
                transfer(0xff);
            }

            select_card(true);
            response = command(0, 0, 0x95);
            select_card(false);
            if (response != 1)
            {
                thread_sleep(2);
            }
        }
    }

    if (response != 1)
    {
        kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
        return VFS_NO_MEDIA;
    }

    select_card(true);
    response = command(8, 0x1aa, 0x87);
    uint8_t r7[4] = {0};
    bool v2 = response == 1;
    if (v2)
    {
        read_bytes(r7, sizeof r7);
        v2 = r7[2] == 1 && r7[3] == 0xaa;
    }

    select_card(false);
    uint32_t start = kernel_ticks();
    bool ready = false;
    while ((uint32_t)(kernel_ticks() - start) < 1000)
    {
        select_card(true);
        response = command(55, 0, 0xff);
        response = response <= 1 ? command(41, v2 ? 0x40000000 : 0, 0xff) : 0xff;
        select_card(false);
        if (response == 0)
        {
            ready = true;
            break;
        }

        thread_sleep(1);
    }

    if (!ready)
    {
        kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
        return VFS_NO_MEDIA;
    }

    select_card(true);
    response = command(58, 0, 0xff);
    uint8_t ocr[4] = {0};
    if (response == 0)
    {
        read_bytes(ocr, sizeof ocr);
        high_capacity = (ocr[0] & 0x40) != 0;
    }

    select_card(false);
    if (!response && !high_capacity)
    {
        select_card(true);
        response = command(16, 512, 0xff);
        select_card(false);
    }

    uint32_t actual_baud = kernel_spi_set_baudrate(config.bus, config.baud);
    if (response != 0 || !actual_baud)
    {
        kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
        return VFS_IO;
    }

    uint8_t cid[16];
    select_card(true);
    bool cid_ok = command(10, 0, 0xff) == 0 && data_token();
    if (cid_ok)
    {
        read_bytes(cid, sizeof cid);
        transfer(0xff);
        transfer(0xff);
        cid_decode(cid);
    }

    select_card(false);
    uint8_t csd[16];
    select_card(true);
    bool csd_ok = command(9, 0, 0xff) == 0 && data_token();
    if (csd_ok)
    {
        read_bytes(csd, sizeof csd);
        transfer(0xff);
        transfer(0xff);
        csd_ok = csd_capacity(csd);
    }

    select_card(false);
    select_card(true);
    response = command(17, 0, 0x55);
    bool ok = response == 0 && data_token();
    uint8_t sector[512];
    if (ok)
    {
        read_bytes(sector, sizeof sector);
        transfer(0xff);
        transfer(0xff);
    }

    select_card(false);
    kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
    mounted = ok && csd_ok;
    if (mounted)
    {
        disk.baud = actual_baud;
        disk.requested_baud = config.baud;
        disk.bytes = (uint64_t)disk.sectors * disk.sector_size;
        strncpy(disk.type, high_capacity ? "SDHC" : "SD", sizeof disk.type - 1);
    }

    return mounted ? VFS_OK : VFS_IO;
}

enum vfs_status sd_spi_read_sector(uint32_t sector, void *data)
{
    if (!mounted || !data || !kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
    {
        return VFS_BUSY;
    }

    uint8_t response;
    select_card(true);
    response = command(17, high_capacity ? sector : sector * 512, sector ? 0xff : 0x55);
    bool ok = response == 0 && data_token();
    if (ok)
    {
        read_bytes(data, 512);
        transfer(0xff);
        transfer(0xff);
    }

    select_card(false);
    kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
    return ok ? VFS_OK : VFS_IO;
}

enum vfs_status sd_spi_write_sectors(uint32_t sector, const void *data, size_t count)
{
    if (!mounted || !data || !count || !kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
    {
        return VFS_BUSY;
    }

    const uint8_t *bytes = data;
    select_card(true);
    if (count > 1)
    {
        bool prepared = command(55, 0, 0xff) <= 1 &&
                        command(23, (uint32_t)count, 0xff) == 0;
        if (!prepared)
        {
            select_card(false);
            kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
            return VFS_IO;
        }
    }

    select_card(false);
    select_card(true);
    bool ok = command(count == 1 ? 24 : 25,
                      high_capacity ? sector : sector * 512, 0xff) == 0;
    for (size_t block = 0; block < count && ok; block++)
    {
        transfer(count == 1 ? 0xfe : 0xfc);
        spi_write_blocking(instance(), bytes + block * 512, 512);
        transfer(0xff);
        transfer(0xff);
        uint8_t response = 0xff;
        uint32_t start = kernel_ticks();
        do
        {
            response = transfer(0xff);
        }
        while ((response & 0x1f) == 0x1f &&
               (uint32_t)(kernel_ticks() - start) < 200);

        ok = (response & 0x1f) == 0x05;
        if (ok)
        {
            start = kernel_ticks();
            uint64_t busy_start = kernel_ticks() * 1000ull;
            while ((uint32_t)(kernel_ticks() - start) < 200)
            {
                if (transfer(0xff) == 0xff)
                {
                    break;
                }
            }

            uint32_t busy_us = (uint32_t)((kernel_ticks() * 1000ull - busy_start));
            write_stats.total_busy_us += busy_us;
            write_stats.busy_count++;
            if (busy_us > write_stats.max_busy_us)
            {
                write_stats.max_busy_us = busy_us;
            }
        }
    }

    if (count > 1)
    {
        write_stats.multi_write_count++;
        transfer(0xfd);
        transfer(0xff);
        uint32_t start = kernel_ticks();
        while ((uint32_t)(kernel_ticks() - start) < 200 && transfer(0xff) != 0xff)
        {
        }
    }

    select_card(false);
    kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
    return ok ? VFS_OK : VFS_IO;
}

enum vfs_status sd_spi_write_sector(uint32_t sector, const void *data)
{
    return sd_spi_write_sectors(sector, data, 1);
}

void sd_spi_unmount(void)
{
    mounted = false;
}

void sd_spi_disk_info(struct vfs_disk_info *info)
{
    if (info)
    {
        *info = disk;
    }
}
