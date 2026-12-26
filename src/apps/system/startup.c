#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../../process.h"
#include "../../startup.h"

const struct process app_startup;

static int status(enum startup_status status)
{
    switch (status)
    {
    case STARTUP_OK:
        return EXIT_SUCCESS;

    case STARTUP_INVALID:
        process_print("startup: invalid command or index\n");
        break;

    case STARTUP_FULL:
        process_print("startup: configuration is full\n");
        break;

    case STARTUP_NOT_FOUND:
        process_print("startup: no entry at that index\n");
        break;

    case STARTUP_FLASH_ERROR:
        process_print("startup: could not save flash configuration\n");
        break;

    case STARTUP_DENIED:
        process_print("startup: run directly in the console\n");
        break;
    }

    return EXIT_FAILURE;
}

static int main(int argc, char **argv)
{
    if (!kernel_process_service(process_current_id()))
    {
        return status(STARTUP_DENIED);
    }

    if (argc == 1)
    {
        if (!startup_init())
        {
            return status(STARTUP_DENIED);
        }

        unsigned count = startup_count();
        char title[128];

        process_print(FRAME "╔══════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════╗\n");
        snprintf(title, sizeof title, "Startup: %u entries", count);
        process_printf("║ " RESET "%s%*s" FRAME "║\n", title, 128 - (int)strlen(title) - 3, "");
        process_print("╠═══════╤══════════════════════════════════════════════════════════════════════════════════════════════════╤═════════╤═════════╣\n");
        process_print("║ INDEX │ COMMAND                                                                                          │ ENABLED │ RESTART ║\n");
        process_print("╟───────┼──────────────────────────────────────────────────────────────────────────────────────────────────┼─────────┼─────────╢\n");

        for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
        {
            struct startup_entry entry;
            if (startup_get(i, &entry))
            {
                process_printf("║ " RESET "%5u" FRAME " │ " RESET "%-96s " FRAME "│ " RESET "%s " FRAME "│ " RESET "%s " FRAME "║\n",
                               i, entry.command, entry.enabled ? GREEN "Yes    " : RED "No     ", entry.restart ? GREEN "Yes    " : RED "No     ");
            }
        }

        process_print("╚═══════╧══════════════════════════════════════════════════════════════════════════════════════════════════╧═════════╧═════════╝\n" RESET);

        return EXIT_SUCCESS;
    }

    if (strcmp(argv[1], "--add") == 0 && argc >= 3)
    {
        bool restart = false;
        int command = 2;
        if (strcmp(argv[2], "--restart") == 0)
        {
            uint32_t value;
            if (argc < 5 || !process_parse_int(argv[3], &value) || value > 1)
            {
                return status(STARTUP_INVALID);
            }

            restart = value != 0;
            command = 4;
        }

        unsigned index;
        enum startup_status result = startup_add_with_restart(argc - command, argv + command, restart, &index);
        if (result == STARTUP_OK)
        {
            process_printf("startup: added index %u\n", index);
        }

        return status(result);
    }

    if (argc == 3)
    {
        uint32_t index = 10;
        if (strcmp(argv[1], "--delete") == 0 || strcmp(argv[1], "--enable") == 0 || strcmp(argv[1], "--disable") == 0)
        {
            if (!process_parse_int(argv[2], &index) || index >= STARTUP_MAX_ENTRIES)
            {
                process_printf("startup: Arg2=%s invalid index: %lu\n", argv[2], (unsigned long)index);
                return status(STARTUP_INVALID);
            }

            enum startup_status result = strcmp(argv[1], "--delete") == 0 ? startup_delete(index) : startup_enable(index, strcmp(argv[1], "--enable") == 0);
            if (result == STARTUP_OK)
            {
                process_printf("startup: index %lu %s\n", (unsigned long)index, strcmp(argv[1], "--delete") == 0 ? "deleted" : strcmp(argv[1], "--enable") == 0 ? "enabled"
                                                                                                                                                                : "disabled");
            }

            return status(result);
        }
    }

    if (argc == 4 && strcmp(argv[1], "--restart") == 0)
    {
        uint32_t index, restart;
        if (!process_parse_int(argv[2], &index) || index >= STARTUP_MAX_ENTRIES ||
            !process_parse_int(argv[3], &restart) || restart > 1)
        {
            return status(STARTUP_INVALID);
        }

        enum startup_status result = startup_set_restart(index, restart != 0);
        if (result == STARTUP_OK)
        {
            process_printf("startup: index %lu restart %lu\n", (unsigned long)index, (unsigned long)restart);
        }

        return status(result);
    }

    process_print(app_startup.usage);

    return EXIT_FAILURE;
}

const struct process app_startup = {
    .name = "startup",
    .help = "Manage apps launched at startup",
    .usage = "usage: startup [--add [--restart <0|1>] <command> [args] | --delete <index> | --enable <index> | --disable <index> | --restart <index> <0|1>]\n",
    .shell = true,
    .entry = main,
};
