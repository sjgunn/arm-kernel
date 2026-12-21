#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/stdio.h"

#include "apps.h"

static void reboot(struct app_context *context)
{
    if (context->argc != 1)
    {
        app_printf(context, "usage: reboot\n");
        return;
    }

    app_printf(context, "rebooting...\n");

    stdio_flush();
    watchdog_reboot(0, 0, 100);
}

static void usbboot(struct app_context *context)
{
    if (context->argc != 1)
    {
        app_printf(context, "usage: usbboot\n");
        return;
    }

    app_printf(context, "entering USB boot mode...\n");

    stdio_flush();
    reset_usb_boot(0, 0);
}

const struct app app_reboot = {
    .name = "reboot",
    .help = "reboot the Pico and run the flashed firmware",
    .usage = "usage: reboot\n",
    .shell = true,
    .entry = reboot,
};

const struct app app_usbboot = {
    .name = "usbboot",
    .help = "reboot into BOOTSEL USB drive mode",
    .usage = "usage: usbboot\n",
    .shell = true,
    .entry = usbboot,
};
