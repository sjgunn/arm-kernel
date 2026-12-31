#include <stdlib.h>
#include <string.h>
#include "hardware/gpio.h"
#include "../process.h"

#define BLINK_PIN 25

const struct process app_blink;

static void stop(uint32_t alarm)
{
    if (alarm)
    {
        kernel_alarm_cancel(alarm);
    }

    gpio_put(BLINK_PIN, false);
}

static void cleanup(void)
{
    stop(0);
}

static int main(int argc, char **argv)
{
    uint32_t period = 250;
    uint32_t alarm = 0;
    bool use_alarm = false;
    if (argc == 3 && strcmp(argv[1], "--alarm") == 0)
    {
        use_alarm = true;
    }

    else if (argc == 2 && strcmp(argv[1], "--alarm") == 0)
    {
        use_alarm = true;
    }

    else if (argc == 2)
    {
        if (!process_parse_int(argv[1], &period))
        {
            process_print(app_blink.usage);
            return EXIT_FAILURE;
        }
    }

    else if (argc != 1)
    {
        process_print(app_blink.usage);
        return EXIT_FAILURE;
    }

    if (argc == 3 && (!process_parse_int(argv[2], &period)))
    {
        process_print(app_blink.usage);
        return EXIT_FAILURE;
    }

    if (!period || period > 60000)
    {
        process_print(app_blink.usage);
        return EXIT_FAILURE;
    }

    kernel_gpio_init(BLINK_PIN);
    gpio_set_dir(BLINK_PIN, GPIO_OUT);

    if (use_alarm && !(alarm = kernel_alarm_create(period)))
    {
        stop(0);
        process_print("blink: no alarm available\n");
        return EXIT_FAILURE;
    }

    bool on = false;
    while (!process_cancelled())
    {
        if (use_alarm)
        {
            if (!kernel_alarm_wait(alarm))
            {
                break;
            }
        }

        else
        {
            process_sleep(period);
            if (process_cancelled())
            {
                break;
            }
        }

        on = !on;
        gpio_put(BLINK_PIN, on);
        process_print(on ? "LED on\n" : "LED off\n");
    }

    stop(alarm);
    return EXIT_SUCCESS;
}

const struct process app_blink = {
    .name = "blink",
    .help = "Toggles the on-board LED",
    .usage = "usage: blink [--alarm] [period_ms 1-60000]\n  default: 250 ms; one instance at a time\n--alarm: use kernel alarm for timing instead of process sleeping\n",
    .singleton = true,
    .entry = main,
    .cleanup = cleanup,
};
