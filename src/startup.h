#ifndef STARTUP_H
#define STARTUP_H // Include guard.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "console.h"

#define STARTUP_MAX_ENTRIES 16                       // Startup configuration result: max entries.
#define STARTUP_COMMAND_SIZE (CONSOLE_LINE_SIZE + 1) // Startup configuration result: command size.
#define STARTUP_IMAGE_BYTES (((12 + STARTUP_MAX_ENTRIES * (STARTUP_COMMAND_SIZE + 3) + 255) / 256) * 256) // Startup image rounded to whole flash pages.
#define STARTUP_RESTART_LIMIT 5 // Maximum automatic restarts after crashes.

/**
 * @brief Stable-indexed startup command and enabled flag.
 */
struct startup_entry
{
    uint8_t used;                       // Whether an entry is present or how many bytes are used.
    uint8_t enabled;                    // Whether a startup entry is enabled.
    uint8_t restart;                    // Whether crashes automatically restart the entry.
    char command[STARTUP_COMMAND_SIZE]; // Persisted command and arguments as a NUL-terminated string.
};

/**
 * @brief Startup configuration operation result.
 */
enum startup_status
{
    STARTUP_OK,          // Startup configuration result: ok.
    STARTUP_INVALID,     // Startup configuration result: invalid.
    STARTUP_FULL,        // Startup configuration result: full.
    STARTUP_NOT_FOUND,   // Startup configuration result: not found.
    STARTUP_FLASH_ERROR, // Startup configuration result: flash error.
    STARTUP_DENIED,      // Startup configuration result: denied.
};

/**
 * @brief Load and validate the final flash sector; use an empty configuration when blank.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool startup_init(void);

/**
 * @brief Copy a used startup entry by index.
 * @param index Zero-based index.
 * @param out Destination populated on success.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool startup_get(unsigned index, struct startup_entry *out);

/**
 * @brief Count used startup entries.
 * @returns Number of entries or items.
 */
unsigned startup_count(void);

/**
 * @brief Add an enabled command at the first free stable index.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param index Zero-based index.
 * @returns Status code describing the result.
 */
enum startup_status startup_add(int argc, char **argv, unsigned *index);

/**
 * @brief Add an enabled command with an explicit restart policy.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param restart Whether crashes should restart the command.
 * @param index Destination for the assigned index.
 * @returns Status code describing the result.
 */
enum startup_status startup_add_with_restart(int argc, char **argv, bool restart, unsigned *index);

/**
 * @brief Delete a command at its stable index.
 * @param index Zero-based index.
 * @returns Status code describing the result.
 */
enum startup_status startup_delete(unsigned index);

/**
 * @brief Enable or disable an existing command.
 * @param index Zero-based index.
 * @param enabled Whether to enable the entry.
 * @returns Status code describing the result.
 */
enum startup_status startup_enable(unsigned index, bool enabled);

/**
 * @brief Change the crash-restart policy for a startup entry.
 * @param index Zero-based index.
 * @param restart Whether crashes should restart the command.
 * @returns Status code describing the result.
 */
enum startup_status startup_set_restart(unsigned index, bool restart);

/**
 * @brief Launch enabled commands once in index order, recording their arguments.
 * @returns None.
 */
void startup_run(void);

/**
 * @brief Monitor startup processes and launch due crash restarts.
 * @returns None.
 */
void startup_poll(void);

#endif
