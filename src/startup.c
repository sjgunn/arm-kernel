#include "startup.h"

#include <string.h>

#include "arch.h"
#include "kernel.h"
#include "process.h"

#ifdef PICO_ON_DEVICE
#include "hardware/flash.h"
#include "hardware/regs/addressmap.h"
#include "pico/flash.h"
#endif

#define STARTUP_MAGIC 0x53545550u
#define STARTUP_PADDING (STARTUP_IMAGE_BYTES - 12 - STARTUP_MAX_ENTRIES * sizeof(struct startup_entry))

struct startup_image
{
    uint32_t magic;
    uint32_t generation;
    struct startup_entry entries[STARTUP_MAX_ENTRIES];
    uint32_t crc;
    uint8_t padding[STARTUP_PADDING];
};

_Static_assert(sizeof(struct startup_entry) == STARTUP_COMMAND_SIZE + 2, "startup entries must be packed");
_Static_assert(sizeof(struct startup_image) == STARTUP_IMAGE_BYTES, "startup image must fill whole flash pages");
_Static_assert(STARTUP_IMAGE_BYTES % 256 == 0, "startup image must be page aligned");

static struct startup_image config;
static struct startup_image pending;
static int active_sector = -1;
static bool loaded, ran;

#ifdef PICO_ON_DEVICE
static const struct startup_image *startup_flash_image(unsigned sector)
{
    return (const struct startup_image *)(XIP_BASE + PICO_FLASH_SIZE_BYTES - STARTUP_SECTORS * FLASH_SECTOR_SIZE + sector * FLASH_SECTOR_SIZE);
}

struct startup_flash_operation
{
    unsigned sector;
    const struct startup_image *image;
};

static void __no_inline_not_in_flash_func(startup_flash_program)(void *arg)
{
    const struct startup_flash_operation *operation = arg;
    uint32_t offset = PICO_FLASH_SIZE_BYTES - STARTUP_SECTORS * FLASH_SECTOR_SIZE + operation->sector * FLASH_SECTOR_SIZE;
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
    flash_range_program(offset, (const uint8_t *)operation->image, STARTUP_IMAGE_BYTES);
}

static bool startup_flash_write(unsigned sector, const struct startup_image *image)
{
    struct startup_flash_operation operation = {.sector = sector, .image = image};
    return flash_safe_execute(startup_flash_program, &operation, 1000) == PICO_OK;
}
#else
const struct startup_image *startup_flash_image(unsigned sector);
bool startup_flash_write(unsigned sector, const struct startup_image *image);
#endif

static uint32_t startup_crc(const struct startup_image *image)
{
    const uint8_t *bytes = (const uint8_t *)image;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < offsetof(struct startup_image, crc); i++)
    {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        }
    }

    return ~crc;
}

static bool startup_blank(const struct startup_image *image)
{
    const uint8_t *bytes = (const uint8_t *)image;
    for (size_t i = 0; i < STARTUP_IMAGE_BYTES; i++)
    {
        if (bytes[i] != 0xff)
        {
            return false;
        }
    }

    return true;
}

static bool startup_valid(const struct startup_image *image)
{
    if (image->magic != STARTUP_MAGIC || !image->generation || image->crc != startup_crc(image))
    {
        return false;
    }

    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        const struct startup_entry *entry = &image->entries[i];
        if (entry->used > 1 || entry->enabled > 1 || (!entry->used && entry->enabled))
        {
            return false;
        }

        if (entry->used)
        {
            size_t length = 0;
            while (length < sizeof entry->command && entry->command[length])
            {
                unsigned char c = (unsigned char)entry->command[length++];
                if (c < 0x20 || c > 0x7e)
                {
                    return false;
                }
            }

            if (!length || length == sizeof entry->command)
            {
                return false;
            }
        }
    }

    return true;
}

static bool startup_newer(uint32_t generation, uint32_t previous)
{
    return !previous || (int32_t)(generation - previous) > 0;
}

bool startup_init(void)
{
    if (!arch_privileged())
    {
        return false;
    }

    if (loaded)
    {
        return true;
    }

    memset(&config, 0, sizeof config);
    config.magic = STARTUP_MAGIC;
    active_sector = -1;
    bool corrupt = false;
    for (unsigned sector = 0; sector < STARTUP_SECTORS; sector++)
    {
        const struct startup_image *image = startup_flash_image(sector);
        if (startup_valid(image))
        {
            if (active_sector < 0 || startup_newer(image->generation, config.generation))
            {
                memcpy(&config, image, sizeof config);
                active_sector = (int)sector;
            }
        }

        else if (!startup_blank(image))
        {
            corrupt = true;
        }
    }

    loaded = true;
    if (corrupt)
    {
        kernel_message("startup", SEVERITY_WARNING, "Invalid flash configuration sector; using %s",
                       active_sector >= 0 ? "the other sector" : "an empty configuration");
    }

    return true;
}

bool startup_get(unsigned index, struct startup_entry *out)
{
    if (!startup_init() || index >= STARTUP_MAX_ENTRIES || !out || !config.entries[index].used)
    {
        return false;
    }

    *out = config.entries[index];
    return true;
}

unsigned startup_count(void)
{
    if (!startup_init())
    {
        return 0;
    }

    unsigned count = 0;
    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        count += config.entries[i].used;
    }

    return count;
}

static enum startup_status startup_save(void)
{
    unsigned sector = active_sector == 0 ? 1 : 0;
    pending.generation = config.generation == UINT32_MAX ? 1 : config.generation + 1;
    pending.crc = startup_crc(&pending);
    if (!startup_flash_write(sector, &pending) || memcmp(startup_flash_image(sector), &pending, sizeof pending) != 0)
    {
        return STARTUP_FLASH_ERROR;
    }

    memcpy(&config, &pending, sizeof config);
    active_sector = (int)sector;
    return STARTUP_OK;
}

enum startup_status startup_add(int argc, char **argv, unsigned *index)
{
    if (!startup_init())
    {
        return STARTUP_DENIED;
    }

    if (argc < 1 || argc > CONSOLE_MAX_ARGS || !argv || !index || !argv[0] || !process_known(argv[0]) || strcmp(argv[0], "startup") == 0)
    {
        return STARTUP_INVALID;
    }

    char command[STARTUP_COMMAND_SIZE];
    size_t used = 0;
    for (int i = 0; i < argc; i++)
    {
        if (!argv[i] || !*argv[i])
        {
            return STARTUP_INVALID;
        }

        size_t length = strlen(argv[i]);
        if (used + (i != 0) + length >= sizeof command)
        {
            return STARTUP_INVALID;
        }

        if (i)
        {
            command[used++] = ' ';
        }

        for (size_t j = 0; j < length; j++)
        {
            unsigned char c = (unsigned char)argv[i][j];
            if (c < 0x20 || c > 0x7e)
            {
                return STARTUP_INVALID;
            }
        }

        memcpy(command + used, argv[i], length);
        used += length;
    }

    command[used] = '\0';
    unsigned free = 0;
    while (free < STARTUP_MAX_ENTRIES && config.entries[free].used)
    {
        free++;
    }

    if (free == STARTUP_MAX_ENTRIES)
    {
        return STARTUP_FULL;
    }

    memcpy(&pending, &config, sizeof pending);
    struct startup_entry *entry = &pending.entries[free];
    entry->used = 1;
    entry->enabled = 1;
    memcpy(entry->command, command, used + 1);
    enum startup_status status = startup_save();
    if (status == STARTUP_OK)
    {
        *index = free;
    }

    return status;
}

enum startup_status startup_delete(unsigned index)
{
    if (!startup_init())
    {
        return STARTUP_DENIED;
    }

    if (index >= STARTUP_MAX_ENTRIES || !config.entries[index].used)
    {
        return STARTUP_NOT_FOUND;
    }

    memcpy(&pending, &config, sizeof pending);
    memset(&pending.entries[index], 0, sizeof pending.entries[index]);
    return startup_save();
}

enum startup_status startup_enable(unsigned index, bool enabled)
{
    if (!startup_init())
    {
        return STARTUP_DENIED;
    }

    if (index >= STARTUP_MAX_ENTRIES || !config.entries[index].used)
    {
        return STARTUP_NOT_FOUND;
    }

    if (config.entries[index].enabled == enabled)
    {
        return STARTUP_OK;
    }

    memcpy(&pending, &config, sizeof pending);
    pending.entries[index].enabled = enabled;
    return startup_save();
}

static int startup_split(char *command, char **argv)
{
    int argc = 0;
    char *p = command;
    while (*p)
    {
        while (*p == ' ')
        {
            p++;
        }

        if (!*p)
        {
            break;
        }

        if (argc == CONSOLE_MAX_ARGS)
        {
            return -1;
        }

        argv[argc++] = p;
        while (*p && *p != ' ')
        {
            p++;
        }

        if (*p)
        {
            *p++ = '\0';
        }
    }

    return argc;
}

void startup_run(void)
{
    if (!startup_init() || ran)
    {
        return;
    }

    ran = true;
    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        const struct startup_entry *entry = &config.entries[i];
        if (!entry->used || !entry->enabled)
        {
            continue;
        }

        char command[STARTUP_COMMAND_SIZE];
        memcpy(command, entry->command, sizeof command);
        char *argv[CONSOLE_MAX_ARGS];
        int argc = startup_split(command, argv);
        if (argc <= 0 || !process_known(argv[0]) || strcmp(argv[0], "startup") == 0)
        {
            kernel_message("startup", SEVERITY_WARNING, "Could not start %s: unknown command", entry->command);
            continue;
        }

        if (process_shell(argv[0]))
        {
            int result = 0;
            kernel_message("startup", SEVERITY_NORMAL, "Started %s (console)", entry->command);
            if (!process_invoke(argv[0], argc, argv, &result) || result)
            {
                kernel_message("startup", SEVERITY_WARNING, "Startup command failed: %s (console)", entry->command);
            }
        }

        else
        {
            uint32_t id = process_launch(argv[0], argc, argv, false, true);
            if (id)
            {
                kernel_message("startup", SEVERITY_NORMAL, "Started %s (pid %lu)", entry->command, (unsigned long)id);
            }

            else
            {
                kernel_message("startup", SEVERITY_WARNING, "Could not start %s", entry->command);
            }
        }
    }
}
