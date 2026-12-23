#ifndef STARTUP_H
#define STARTUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "console.h"

#define STARTUP_MAX_ENTRIES 16
#define STARTUP_COMMAND_SIZE (CONSOLE_LINE_SIZE + 1)
#define STARTUP_SECTORS 2
#define STARTUP_IMAGE_BYTES 1536

struct startup_entry
{
    uint8_t used;
    uint8_t enabled;
    char command[STARTUP_COMMAND_SIZE];
};

enum startup_status
{
    STARTUP_OK,
    STARTUP_INVALID,
    STARTUP_FULL,
    STARTUP_NOT_FOUND,
    STARTUP_FLASH_ERROR,
    STARTUP_DENIED,
};

bool startup_init(void);
bool startup_get(unsigned index, struct startup_entry *out);
unsigned startup_count(void);
enum startup_status startup_add(int argc, char **argv, unsigned *index);
enum startup_status startup_delete(unsigned index);
enum startup_status startup_enable(unsigned index, bool enabled);
void startup_run(void);

#endif
