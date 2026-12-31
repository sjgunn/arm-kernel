#include <stdlib.h>
#include <string.h>
#include "hardware/gpio.h"
#include "../../process.h"

const struct process app_hx711;

#define HX711_PIO_HZ 1000000
#define HX711_POLL_MS 12
#define HX711_WAIT 0x2020
#define HX711_SET_Y(value) (0xe040 | (value))
#define HX711_SET_CLOCK(value) (0xe000 | (value))
#define HX711_IN 0x4001
#define HX711_DELAY (1u << 8)
#define HX711_JMP_Y(label) (0x0080 | (label))
#define HX711_MOV_Y_X 0xa041
#define HX711_PUSH 0x8040
#define HX711_JMP(label) (label)

static const uint16_t hx711_program[] = {
    HX711_WAIT,                       // wait 0 pin 0: DOUT is ready
    HX711_SET_Y(23),                  // set y, 23: 24 data bits
    HX711_SET_CLOCK(1) | HX711_DELAY, // set pins, 1 [1]
    HX711_IN | HX711_DELAY,           // in pins, 1 [1]
    HX711_SET_CLOCK(0) | HX711_DELAY, // set pins, 0 [1]
    HX711_JMP_Y(2),                   // jmp y--, bit
    HX711_PUSH,                       // push iffull noblock; never stall with PD_SCK high
    HX711_MOV_Y_X,                    // mov y, x: restore gain-dependent extra pulse count
    HX711_SET_CLOCK(1) | HX711_DELAY, // set pins, 1 [1]
    HX711_SET_CLOCK(0) | HX711_DELAY, // set pins, 0 [1]
    HX711_JMP_Y(8),                   // jmp y--, extra
    HX711_JMP(0),                     // jmp ready
};

/**
 * @brief Sign-extend the 24-bit HX711 reading.
 * @param raw Word read from the PIO FIFO.
 * @returns Signed conversion value.
 */
static int32_t decode_sample(uint32_t raw)
{
    raw &= 0xffffff;
    return raw & 0x800000 ? (int32_t)raw - 0x1000000 : (int32_t)raw;
}

/**
 * @brief Start the PIO protocol and publish signed conversions.
 * @param argc Argument count.
 * @param argv Named clock/data pins, key, and optional gain.
 * @returns EXIT_SUCCESS on cancellation, EXIT_FAILURE on invalid input or startup failure.
 */
static int main(int argc, char **argv)
{
    uint32_t clock = 99;
    uint32_t data = 99;
    uint32_t gain = 128;
    const char *key = NULL;

    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--clock") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &clock);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--data") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &data);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--gain") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &gain);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc)
        {
            key = argv[i + 1];
            i++;
            continue;
        }

        i++;
    }

    if (clock == 99 || data == 99 || !key || !*key)
    {
        process_print(app_hx711.usage);
        return EXIT_FAILURE;
    }

    if (clock >= NUM_BANK0_GPIOS)
    {
        process_print("HX711: Invalid clock pin\n");
        return EXIT_FAILURE;
    }

    if (data >= NUM_BANK0_GPIOS || data == clock)
    {
        process_print("HX711: Invalid data pin\n");
        return EXIT_FAILURE;
    }

    if (gain != 32 && gain != 64 && gain != 128)
    {
        process_print(app_hx711.usage);
        return EXIT_FAILURE;
    }

    if (shared_register_result(key, SHARED_TYPE_I32, 0) != SHARED_OK)
    {
        process_message(SEVERITY_CRITICAL, "HX711: Shared key registration failed");
        return EXIT_FAILURE;
    }

    kernel_gpio_init(clock);
    kernel_gpio_init(data);
    gpio_set_dir(clock, GPIO_OUT);
    gpio_put(clock, 0);
    kernel_gpio_pulls(clock, false, true);
    gpio_set_dir(data, GPIO_IN);

    struct kernel_pio_config config = {
        .instructions = hx711_program,
        .length = sizeof hx711_program / sizeof hx711_program[0],
        .origin = -1,
        .set_pin = clock,
        .in_pin = data,
        .push_threshold = 24,
        .initial_x = gain == 128 ? 0 : gain == 32 ? 1
                                                  : 2,
        .shift_right = false,
        .autopush = false,
        .clock_div = kernel_clock_hz() / HX711_PIO_HZ,
    };
    uint32_t handle = kernel_pio_open(&config);
    if (!handle)
    {
        process_message(SEVERITY_ERROR, "HX711: Could not start PIO");
        return EXIT_FAILURE;
    }

    process_message(SEVERITY_NORMAL, "[%s] Clock pin = %lu, Data pin = %lu, Gain = %lu, PIO = %lu, SM = %lu, Handle = %lu",
                    key,
                    (unsigned long)clock, (unsigned long)data, (unsigned long)gain,
                    (unsigned long)((handle - 1) / KERNEL_PIO_STATE_MACHINES),
                    (unsigned long)((handle - 1) % KERNEL_PIO_STATE_MACHINES), (unsigned long)handle);

    while (!process_cancelled())
    {
        uint32_t raw;
        if (kernel_pio_read(handle, &raw))
        {
            int32_t value = decode_sample(raw);
            if (shared_publish_result(key, &value, sizeof value) != SHARED_OK)
            {
                process_message(SEVERITY_CRITICAL, "[%s] Failed to publish result", key);
            }

            else
            {
                process_printf("'%s' = %ld\n", key, (long)value);
            }
        }

        process_sleep(HX711_POLL_MS);
    }

    kernel_pio_close(handle);
    return EXIT_SUCCESS;
}

const struct process app_hx711 = {
    .name = "hx711",
    .help = "Reads a HX711 24-bit ADC",
    .usage = "usage: hx711\n"
             "    --clock <pin>\n"
             "    --data <pin>\n"
             "    --key <key>\n"
             "    [--gain <64(A)|128(A)|32(B)>]\n",
    .entry = main,
};
