#include <stdlib.h>
#include "../../process.h"

static int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    process_printf("entering USB boot mode...\n");
    process_sleep(20);
    kernel_usbboot();
    return EXIT_SUCCESS;
}

const struct process app_usbboot = {
    .name = "usbboot",
    .help = "Reboot into BOOTSEL USB drive mode",
    .usage = "usage: usbboot\n",
    .shell = true,
    .entry = main,
};
