#include "startup.h"

#include <string.h>

#include "arch.h"
#include "kernel.h"
#include "process.h"

#define STARTUP_MAGIC 0x53545552u                                                                       // Startup flash format identifier with restart policy.
#define STARTUP_OLD_MAGIC 0x53545550u                                                                   // Earlier format is ignored without a warning.
#define STARTUP_PADDING (STARTUP_IMAGE_BYTES - 12 - STARTUP_MAX_ENTRIES * sizeof(struct startup_entry)) // Padding to whole flash pages.

#ifdef PICO_ON_DEVICE
#include "hardware/flash.h"
#include "hardware/regs/addressmap.h"
#include "pico/flash.h"

#define STARTUP_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE) // Final flash sector, separate from the firmware image.
#endif

/**
 * @brief Persisted startup image: generation, entries, CRC and flash-page padding.
 */
struct startup_image
{
    uint32_t magic;                                    // Format identifier used to recognize persisted data.
    uint32_t generation;                               // Monotonic configuration or visibility generation.
    struct startup_entry entries[STARTUP_MAX_ENTRIES]; // Stable-indexed startup command entries.
    uint32_t crc;                                      // CRC32 of the preceding persisted image bytes.
    uint8_t padding[STARTUP_PADDING];                  // Padding to a whole flash page.
};

_Static_assert(sizeof(struct startup_entry) == STARTUP_COMMAND_SIZE + 3, "startup entries must be packed");
_Static_assert(sizeof(struct startup_image) == STARTUP_IMAGE_BYTES, "startup image must fill whole flash pages");
_Static_assert(STARTUP_IMAGE_BYTES % 256 == 0, "startup image must be page aligned");
_Static_assert(STARTUP_IMAGE_BYTES <= 4096, "startup image must fit in one flash sector");

static struct startup_image config;  // Validated configuration cached in RAM.
static struct startup_image pending; // Candidate image written to flash on the next save.
static bool loaded;                  // Whether the flash configuration was loaded.
static bool ran;                     // Whether startup commands ran this boot.
static const uint32_t restart_delays[STARTUP_RESTART_LIMIT] = {0, 50, 200, 500, 1000}; // Backoff for consecutive crashes.

/**
 * @brief Runtime-only process tracking for a persisted startup entry.
 */
struct startup_runtime
{
    uint32_t pid; // Current process owner ID.
    uint32_t retry_at; // Scheduler tick at which a restart is due.
    uint8_t crashes; // Consecutive crashes that triggered restart attempts.
    bool retrying; // Whether a restart is pending.
    bool stopping; // Whether a crashed process owner is being terminated.
};

static struct startup_runtime runtime[STARTUP_MAX_ENTRIES]; // Runtime restart state, not persisted.

#ifdef PICO_ON_DEVICE
/**
 * @brief Return the configuration image in the final flash sector.
 * @returns Result of the operation.
 */
static const struct startup_image *startup_flash_image(void);
static uint32_t startup_crc(const struct startup_image *image);
static bool startup_blank(const struct startup_image *image);
static bool startup_valid(const struct startup_image *image);
static enum startup_status startup_save(void);
static int startup_split(char *command, char **argv);

/**
 * @brief Return the configuration image in the final flash sector.
 * @returns Result of the operation.
 */
static const struct startup_image *startup_flash_image(void)
{
    return (const struct startup_image *)(XIP_BASE + STARTUP_FLASH_OFFSET);
}

/**
 * @brief Erase and program the configuration from RAM while flash is unavailable.
 * @param arg Opaque entry argument.
 * @returns None.
 */
static void __no_inline_not_in_flash_func(startup_flash_program)(void *arg)
{
    const struct startup_image *image = arg;
    uint32_t offset = STARTUP_FLASH_OFFSET;
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
    flash_range_program(offset, (const uint8_t *)image, STARTUP_IMAGE_BYTES);
}

/**
 * @brief Write a startup image using the SDK two-core flash lockout.
 * @param image Startup image to validate or write.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool startup_flash_write(struct startup_image *image)
{
    return flash_safe_execute(startup_flash_program, image, 1000) == PICO_OK;
}
#else
const struct startup_image *startup_flash_image(void);
bool startup_flash_write(struct startup_image *image);
#endif

/**
 * @brief Calculate CRC32 of the serialized startup header and entries.
 * @param image Startup image to validate or write.
 * @returns CRC32 of the serialized header and entries.
 */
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

/**
 * @brief Check whether the startup flash image is erased.
 * @param image Startup image to validate or write.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

/**
 * @brief Validate the magic, CRC and entry data of a startup image.
 * @param image Startup image to validate or write.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool startup_valid(const struct startup_image *image)
{
    if (image->magic != STARTUP_MAGIC || !image->generation || image->crc != startup_crc(image))
    {
        return false;
    }

    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        const struct startup_entry *entry = &image->entries[i];
        if (entry->used > 1 || entry->enabled > 1 || entry->restart > 1 ||
            (!entry->used && (entry->enabled || entry->restart)))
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

/**
 * @brief Program a new generation and update RAM only after verification.
 * @returns Status code describing the result.
 */
static enum startup_status startup_save(void)
{
    pending.generation = config.generation == UINT32_MAX ? 1 : config.generation + 1;
    pending.crc = startup_crc(&pending);
    if (!startup_flash_write(&pending) || memcmp(startup_flash_image(), &pending, sizeof pending) != 0)
    {
        return STARTUP_FLASH_ERROR;
    }

    memcpy(&config, &pending, sizeof config);
    return STARTUP_OK;
}

/**
 * @brief Split a persisted command into words without allocating memory.
 * @param command Command buffer to split or invoke.
 * @param argv Argument vector.
 * @returns Argument count, or -1 if the command exceeds the limit.
 */
static int startup_split(char *command, char **argv)
{
    int argc = 0;      // Number of arguments, including the command name.
    char *p = command; // P.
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

    return argc; // Number of arguments, including the command name.
}

/**
 * @brief Load and validate the final flash sector; use an empty configuration when blank.
 * @returns True on success or when the condition holds; false otherwise.
 */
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
    memset(runtime, 0, sizeof runtime);
    config.magic = STARTUP_MAGIC;
    const struct startup_image *image = startup_flash_image();
    if (startup_valid(image))
    {
        memcpy(&config, image, sizeof config);
    }

    else if (image->magic != STARTUP_OLD_MAGIC && !startup_blank(image))
    {
        kernel_message("startup", SEVERITY_WARNING, "Invalid flash configuration; using an empty configuration");
    }

    loaded = true;
    return true;
}

/**
 * @brief Copy a used startup entry by index.
 * @param index Zero-based index.
 * @param out Destination populated on success.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool startup_get(unsigned index, struct startup_entry *out)
{
    if (!startup_init() || index >= STARTUP_MAX_ENTRIES || !out || !config.entries[index].used)
    {
        return false;
    }

    *out = config.entries[index];
    return true;
}

/**
 * @brief Count used startup entries.
 * @returns Number of entries or items.
 */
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

/**
 * @brief Startup configuration operation result.
 */
enum startup_status startup_add(int argc, char **argv, unsigned *index)
{
    return startup_add_with_restart(argc, argv, false, index);
}

/**
 * @brief Add an enabled command with an explicit restart policy.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param restart Whether crashes should restart the command.
 * @param index Destination for the assigned index.
 * @returns Status code describing the result.
 */
enum startup_status startup_add_with_restart(int argc, char **argv, bool restart, unsigned *index)
{
    if (!startup_init())
    {
        return STARTUP_DENIED;
    }

    if (argc < 1 || argc > CONSOLE_MAX_ARGS || !argv || !index || !argv[0] || !process_known(argv[0]) ||
        strcmp(argv[0], "startup") == 0 || (restart && process_shell(argv[0])))
    {
        return STARTUP_INVALID;
    }

    char command[STARTUP_COMMAND_SIZE]; // Persisted command and arguments as a NUL-terminated string.
    size_t used = 0;                    // Whether an entry is present or how many bytes are used.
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
    unsigned free = 0; // Free.
    while (free < STARTUP_MAX_ENTRIES && config.entries[free].used)
    {
        free++;
    }

    if (free == STARTUP_MAX_ENTRIES)
    {
        return STARTUP_FULL;
    }

    memcpy(&pending, &config, sizeof pending);
    struct startup_entry *entry = &pending.entries[free]; // Function executed when the process or thread starts.
    entry->used = 1;
    entry->enabled = 1;
    entry->restart = restart;
    memcpy(entry->command, command, used + 1);
    enum startup_status status = startup_save(); // Status.
    if (status == STARTUP_OK)
    {
        *index = free;
        memset(&runtime[free], 0, sizeof runtime[free]);
    }

    return status;
}

/**
 * @brief Startup configuration operation result.
 */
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
    enum startup_status status = startup_save();
    if (status == STARTUP_OK)
    {
        memset(&runtime[index], 0, sizeof runtime[index]);
    }

    return status;
}

/**
 * @brief Startup configuration operation result.
 */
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
    enum startup_status status = startup_save();
    if (status == STARTUP_OK)
    {
        runtime[index].retrying = false;
        runtime[index].stopping = false;
        runtime[index].crashes = 0;
    }

    return status;
}

/**
 * @brief Change the crash-restart policy for a startup entry.
 * @param index Zero-based index.
 * @param restart Whether crashes should restart the command.
 * @returns Status code describing the result.
 */
enum startup_status startup_set_restart(unsigned index, bool restart)
{
    if (!startup_init())
    {
        return STARTUP_DENIED;
    }

    if (index >= STARTUP_MAX_ENTRIES || !config.entries[index].used)
    {
        return STARTUP_NOT_FOUND;
    }

    if (config.entries[index].restart == restart)
    {
        return STARTUP_OK;
    }

    if (restart)
    {
        char command[STARTUP_COMMAND_SIZE];
        memcpy(command, config.entries[index].command, sizeof command);
        char *argv[CONSOLE_MAX_ARGS];
        int argc = startup_split(command, argv);
        if (argc <= 0 || process_shell(argv[0]))
        {
            return STARTUP_INVALID;
        }
    }

    memcpy(&pending, &config, sizeof pending);
    pending.entries[index].restart = restart;
    enum startup_status status = startup_save();
    if (status == STARTUP_OK)
    {
        runtime[index].retrying = false;
        runtime[index].stopping = false;
        runtime[index].crashes = 0;
    }

    return status;
}

/**
 * @brief Launch one configured command, retaining its process ID for monitoring.
 * @param index Startup entry index.
 * @returns Process ID for background commands, or zero for shell commands and failures.
 */
static uint32_t startup_launch(unsigned index)
{
    const struct startup_entry *entry = &config.entries[index];
    char command[STARTUP_COMMAND_SIZE];
    memcpy(command, entry->command, sizeof command);
    char *argv[CONSOLE_MAX_ARGS];
    int argc = startup_split(command, argv);
    if (argc <= 0 || !process_known(argv[0]) || strcmp(argv[0], "startup") == 0)
    {
        kernel_message("startup", SEVERITY_WARNING, "Could not start %s: unknown command", entry->command);
        return 0;
    }

    if (process_shell(argv[0]))
    {
        int result = 0;
        kernel_message("startup", SEVERITY_NORMAL, "Started %s (console)", entry->command);
        if (!process_invoke(argv[0], argc, argv, &result) || result)
        {
            kernel_message("startup", SEVERITY_WARNING, "Startup command failed: %s (console)", entry->command);
        }

        return 0;
    }

    uint32_t pid = process_launch(argv[0], argc, argv, false, true);
    if (!pid)
    {
        kernel_message("startup", SEVERITY_WARNING, "Could not start %s", entry->command);
    }

    return pid;
}

/**
 * @brief Launch enabled commands once in index order, recording their arguments.
 * @returns None.
 */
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

        runtime[i].pid = startup_launch(i);
    }
}

/**
 * @brief Monitor startup processes and launch due crash restarts.
 * @returns None.
 */
void startup_poll(void)
{
    if (!ran)
    {
        return;
    }

    uint32_t now = kernel_ticks();
    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        const struct startup_entry *entry = &config.entries[i];
        struct startup_runtime *state = &runtime[i];
        if (!entry->used || !entry->enabled || !entry->restart)
        {
            continue;
        }

        if (state->pid)
        {
            enum process_exit_reason reason = kernel_process_exit_reason(state->pid);
            if (reason == PROCESS_EXIT_CRASHED && process_exists(state->pid) && !state->stopping)
            {
                state->stopping = true;
                process_kill(state->pid);
            }

            if (process_exists(state->pid))
            {
                continue;
            }

            state->pid = 0;
            state->stopping = false;
            if (reason != PROCESS_EXIT_CRASHED)
            {
                state->retrying = false;
                continue;
            }

            if (state->crashes >= STARTUP_RESTART_LIMIT)
            {
                state->retrying = false;
                kernel_message("startup", SEVERITY_WARNING, "Restart limit reached: %s", entry->command);
                continue;
            }

            uint32_t delay = restart_delays[state->crashes++];
            state->retry_at = now + delay / KERNEL_TICK_MS;
            state->retrying = true;
            kernel_message("startup", SEVERITY_WARNING, "Restarting %s in %lu ms (attempt %u/%u)", entry->command,
                           (unsigned long)delay, (unsigned)state->crashes, STARTUP_RESTART_LIMIT);
        }

        if (state->retrying && (int32_t)(now - state->retry_at) >= 0)
        {
            state->pid = startup_launch(i);
            if (state->pid)
            {
                state->retrying = false;
            }

            else
            {
                state->retry_at = now + 100 / KERNEL_TICK_MS;
            }
        }
    }
}
