#include "../process.h"
#include "../kernel.h"
#include <stdlib.h>

#define CATEGORY_COLOR "\x1b[38;5;208m"
#define TIME_COLOR "\x1b[32m"
#define RESET_COLOR "\x1b[0m"
#define WARNING_COLOR "\x1b[33m"
#define ERROR_COLOR "\x1b[31m"
#define CRITICAL_COLOR "\x1b[1;91m"

// Split each line at the colon: process_printf() accepts 159 characters, and
// the longest category, text and colors together would exceed that.
_Static_assert(sizeof("[4294967.295] ") - 1 + sizeof(TIME_COLOR) - 1 + sizeof(RESET_COLOR) - 1 +
                       sizeof(CATEGORY_COLOR) - 1 + sizeof(RESET_COLOR) - 1 + sizeof(": ") - 1 + KERNEL_MESSAGE_CATEGORY_SIZE - 1 <=
                   159,
               "the dmesg prefix must fit in one process_printf()");
_Static_assert(sizeof(CRITICAL_COLOR) - 1 + sizeof(RESET_COLOR) - 1 + sizeof("\n") - 1 + KERNEL_MESSAGE_TEXT_SIZE - 1 <= 159,
               "the dmesg message must fit in one process_printf()");

static const char *severity_color(enum severity severity)
{
    switch (severity)
    {
    case SEVERITY_WARNING:
        return WARNING_COLOR;

    case SEVERITY_ERROR:
        return ERROR_COLOR;

    case SEVERITY_CRITICAL:
        return CRITICAL_COLOR;

    default:
        return ""; // normal, or an unknown severity: the terminal's default
    }
}

// Prints every message in the kernel's message buffer, oldest first:
//
//   [    0.000] kernel: started
//
// The time is in seconds since the kernel started.
static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_printf(app_dmesg.usage);
        return EXIT_FAILURE;
    }

    uint64_t position = 0;
    struct message_info message;
    while (!process_cancelled() && kernel_message_read(&position, &message))
    {
        uint32_t ticks_per_second = 1000 / KERNEL_TICK_MS;
        process_print_begin();
        process_printf(TIME_COLOR "[%5lu.%03lu]" RESET_COLOR " " CATEGORY_COLOR "%s" RESET_COLOR ": ",
                       (unsigned long)(message.tick / ticks_per_second),
                       (unsigned long)(message.tick % ticks_per_second * KERNEL_TICK_MS), message.category);
        process_printf("%s%s" RESET_COLOR "\n", severity_color(message.severity), message.text);
        process_print_end();
    }

    return EXIT_SUCCESS;
}

const struct process app_dmesg = {
    .name = "dmesg",
    .help = "Displays messages from the kernel and processes' message buffer, oldest first",
    .usage = "usage: dmesg\n",
    .shell = true,
    .entry = main,
};
