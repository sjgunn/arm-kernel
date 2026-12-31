#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../process.h"
#include "../../vfs/vfs.h"

const struct process app_ls;

static void attributes(uint16_t value, char out[7])
{
    out[0] = value & 0x10 ? 'd' : '-';
    out[1] = value & 0x01 ? 'r' : 'w';
    out[2] = value & 0x20 ? 'a' : '-';
    out[3] = value & 0x02 ? 'h' : '-';
    out[4] = value & 0x04 ? 's' : '-';
    out[5] = ' ';
    out[6] = '\0';
}

static void date(uint16_t date, uint16_t time, char out[20])
{
    snprintf(out, 20, "%04u-%02u-%02u %02u:%02u",
             ((date >> 9) & 127) + 1980, (date >> 5) & 15, date & 31,
             (time >> 11) & 31, (time >> 5) & 63);
}

static int main(int argc, char **argv)
{
    if (argc > 2 || (argc == 2 && argv[1][0] == '-'))
    {
        process_print(app_ls.usage);
        return EXIT_FAILURE;
    }

    struct vfs_dir_entry entries[16];
    size_t used = 0;
    uint64_t total = 0;
    enum vfs_status status = vfs_list(argc == 2 ? argv[1] : ".", entries,
                                      sizeof entries / sizeof entries[0], &used, &total);
    if (status != VFS_OK)
    {
        process_printf("ls: %s\n", vfs_status_text(status));
        return EXIT_FAILURE;
    }

    process_print_begin();
    process_print(FRAME "╔════════╤═══════════════════╤═══════════════════╤════════════╤════════════════════════════════════════════════════════════════════╗\n");
    process_print(FRAME "║ ATTR   │ CREATED           │ MODIFIED          │ SIZE       │ NAME                                                               ║\n");
    process_print(FRAME "╟────────┼───────────────────┼───────────────────┼────────────┼────────────────────────────────────────────────────────────────────╢\n");
    for (size_t i = 0; i < used; i++)
    {
        char attr[7], created[20], modified[20];
        attributes(entries[i].attributes, attr);
        date(entries[i].created_date, entries[i].created_time, created);
        date(entries[i].modified_date, entries[i].modified_time, modified);
        const char *name_color = entries[i].attributes & 0x02 ? DIM :
                                 entries[i].attributes & 0x10 ? BLUE : RESET;
        process_printf(FRAME "║ " RESET "%-6s" FRAME " │ " RESET "%-17s" FRAME " │ " RESET
                       "%-17s" FRAME " │ " RESET "%10lu" FRAME " │ %s%-66s" RESET FRAME " ║\n",
                       attr, created, modified, (unsigned long)entries[i].size,
                       name_color, entries[i].name);
    }

    process_print(FRAME "╠════════╧═══════════════════╧═══════════════════╪════════════╧════════════════════════════════════════════════════════════════════╣\n");
    process_printf(FRAME "║ " RESET "Total" FRAME "%42s" RESET "%10llu bytes"
                   FRAME " %66s║\n", "", (unsigned long long)total, "");
    process_print(FRAME "╚════════════════════════════════════════════════╧════════════╧════════════════════════════════════════════════════════════════════╝" RESET "\n");
    process_print_end();
    return EXIT_SUCCESS;
}

const struct process app_ls = {
    .name = "ls",
    .help = "List files in a VFS directory",
    .usage = "usage: ls [path]\n",
    .entry = main,
};
