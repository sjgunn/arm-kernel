#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdio.h"
#include <stdlib.h>
#include "../../process.h"

static int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    process_printf("rebooting...\n");

    stdio_flush();
    watchdog_reboot(0, 0, 100);
    return EXIT_SUCCESS;
}

const struct process app_reboot = {
    .name = "reboot",
    .help = "Reboot the device",
    .usage = "usage: reboot\n",
    .shell = true,
    .entry = main,
};
