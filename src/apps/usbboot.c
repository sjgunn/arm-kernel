#include "../process.h"
#include <stdlib.h>

static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_printf(app_usbboot.usage);
        return EXIT_FAILURE;
    }

    process_printf("entering USB boot mode...\n");
    process_sleep(20);
    kernel_usbboot();
    return EXIT_SUCCESS;
}

const struct process app_usbboot = {
    .name = "usbboot",
    .help = "reboot into BOOTSEL USB drive mode",
    .usage = "usage: usbboot\n",
    .shell = true,
    .entry = main,
};
