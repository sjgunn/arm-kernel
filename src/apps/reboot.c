#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdio.h"
#include <stdlib.h>

#include "../process.h"

static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_printf(app_reboot.usage);
        return EXIT_FAILURE;
    }

    process_printf("rebooting...\n");

    stdio_flush();
    watchdog_reboot(0, 0, 100);
    return EXIT_SUCCESS;
}

const struct process app_reboot = {
    .name = "reboot",
    .help = "reboot the Pico and run the flashed firmware",
    .usage = "usage: reboot\n",
    .shell = true,
    .entry = main,
};
