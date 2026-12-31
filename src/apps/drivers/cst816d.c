#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "../../process.h"

#define CST816D_ADDRESS 0x15           // I2C address of the CST816D touch controller
#define CST816D_CHIP_ID 0xb6           // Expected chip ID for the CST816D
#define CST816D_REG_GESTURE 0x01       // Gesture register address
#define CST816D_REG_CHIP_ID 0xa7       // Chip ID register address
#define CST816D_REG_IRQ_PULSE 0xed     // IRQ pulse register address
#define CST816D_REG_SCAN_PERIOD 0xee   // Scan period register address
#define CST816D_REG_IRQ_CONTROL 0xfa   // IRQ control register address
#define CST816D_REG_DISABLE_SLEEP 0xfe // Disable sleep register address
#define CST816D_POLL_MS 100            // Poll interval in milliseconds for touch events
#define CST816D_RELEASE_POLL_MS 20     // Poll interval in milliseconds for release events
#define CST816D_START_MS 100           // Startup delay in milliseconds according to the datasheet
#define CST816D_START_ATTEMPTS 3       // Number of attempts to check for chip readiness at startup
#define CST816D_DEFAULT_BUS 0          // Default I2C bus index
#define CST816D_DEFAULT_BAUD 400000    // Default I2C baud rate
#define CST816D_MIN_BAUD 10000         // Minimum I2C baud rate
#define CST816D_MAX_BAUD 400000        // Maximum I2C baud rate

const struct process app_cst816d; // CST816D touch controller process instance

/**
 * @brief Touch controller configuration and process-local SDK bus state.
 */
struct cst816d_config
{
    i2c_inst_t i2c;   // Local restart state; the hardware pointer is mapped device memory.
    unsigned bus;     // Kernel bus lock index.
    uint32_t sda;     // SDA GPIO.
    uint32_t scl;     // SCL GPIO.
    uint32_t poll_ms; // Poll interval in milliseconds.
    int last_write;   // Last SDK I2C write result for diagnostics.
    int last_read;    // Last SDK I2C read result for diagnostics.
    uint8_t chip;     // Last chip ID read from the controller.
};

/**
 * @brief Validate that a GPIO is the requested I2C function on the selected bus.
 * @param bus I2C bus index.
 * @param pin GPIO number.
 * @param scl True for SCL, false for SDA.
 * @returns True when the pin has the requested function.
 */
static bool cst816d_pin_valid(unsigned bus, uint32_t pin, bool scl)
{
    return pin < NUM_BANK0_GPIOS && ((pin / 2) & 1u) == bus && (pin & 1u) == scl;
}

/**
 * @brief Check that the bus is idle before starting a blocking SDK transfer.
 * @param config Touch configuration.
 * @returns True when both lines are high.
 */
static bool cst816d_idle(const struct cst816d_config *config)
{
    return gpio_get(config->sda) && gpio_get(config->scl);
}

/**
 * @brief Read consecutive touch registers using a repeated start.
 * @param config Touch configuration.
 * @param reg First register address.
 * @param data Destination buffer.
 * @param length Number of bytes to read.
 * @returns True when all bytes were read.
 */
static bool cst816d_read(struct cst816d_config *config, uint8_t reg, uint8_t *data, size_t length)
{
    if (!kernel_bus_lock(KERNEL_BUS_I2C, config->bus))
    {
        return false;
    }

    if (!cst816d_idle(config))
    {
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    config->last_write = i2c_write_blocking(&config->i2c, CST816D_ADDRESS, &reg, 1, true);
    if (config->last_write != 1)
    {
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    config->last_read = i2c_read_blocking(&config->i2c, CST816D_ADDRESS, data, length, false);
    if (config->last_read != (int)length)
    {
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    if (reg == CST816D_REG_CHIP_ID)
    {
        config->chip = data[0];
    }

    kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
    return true;
}

/**
 * @brief Write one touch-controller register.
 * @param config Touch configuration.
 * @param reg Register address.
 * @param value Register value.
 * @returns True when the write was acknowledged.
 */
static bool cst816d_write(struct cst816d_config *config, uint8_t reg, uint8_t value)
{
    if (!kernel_bus_lock(KERNEL_BUS_I2C, config->bus))
    {
        return false;
    }

    if (!cst816d_idle(config))
    {
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    uint8_t data[] = {reg, value};
    config->last_write = i2c_write_blocking(&config->i2c, CST816D_ADDRESS, data, sizeof data, false);
    kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
    if (config->last_write == (int)sizeof data)
    {
        return true;
    }

    process_message(SEVERITY_WARNING, "CST816D: Register 0x%02x write returned %d/2; continuing", (unsigned)reg, config->last_write);
    return false;
}

/**
 * @brief Verify the chip and try to enable point reporting without auto sleep.
 * @param config Touch configuration.
 * @returns True when the controller is present; optional configuration writes are best-effort.
 */
static bool cst816d_init(struct cst816d_config *config)
{
    uint8_t chip = 0;
    for (unsigned i = 0; i < CST816D_START_ATTEMPTS; i++)
    {
        if (process_cancelled())
        {
            return false;
        }

        process_sleep(CST816D_START_MS);
        if (cst816d_read(config, CST816D_REG_CHIP_ID, &chip, 1) && chip == CST816D_CHIP_ID)
        {
            cst816d_write(config, CST816D_REG_DISABLE_SLEEP, 1);
            cst816d_write(config, CST816D_REG_IRQ_CONTROL, 0x41);
            cst816d_write(config, CST816D_REG_IRQ_PULSE, 1);
            cst816d_write(config, CST816D_REG_SCAN_PERIOD, 1);
            return true;
        }
    }

    return false;
}

/**
 * @brief Read and orient one touch sample for the Waveshare panel.
 * @param config Touch configuration.
 * @param pressed Destination for touch state.
 * @param x Destination for horizontal coordinate.
 * @param y Destination for vertical coordinate.
 * @returns True when a complete sample was read.
 */
static bool cst816d_sample(struct cst816d_config *config, bool *pressed, uint16_t *x, uint16_t *y)
{
    uint8_t data[6];
    if (!cst816d_read(config, CST816D_REG_GESTURE, data, sizeof data))
    {
        return false;
    }

    *pressed = data[1] != 0;
    if (!*pressed)
    {
        return true;
    }

    uint16_t raw_x = (uint16_t)(((data[2] & 0x0f) << 8) | data[3]);
    uint16_t raw_y = (uint16_t)(((data[4] & 0x0f) << 8) | data[5]);

    *x = raw_x;
    *y = raw_y;

    return true;
}

/**
 * @brief Poll the CST816D and publish touch state and coordinates.
 * @param argc Argument count.
 * @param argv IRQ mode, optional bus, baud, pins, dimensions, reset, key prefix and poll interval.
 * @returns EXIT_SUCCESS on cancellation, EXIT_FAILURE on invalid configuration or startup failure.
 */
static int main(int argc, char **argv)
{
    uint32_t bus = CST816D_DEFAULT_BUS;
    uint32_t sda = 99;
    uint32_t scl = 99;
    uint32_t reset = 99;
    uint32_t irq = 99;
    bool irq_selected = false;
    bool irq_enabled = false;
    uint32_t baudrate = CST816D_DEFAULT_BAUD;
    uint32_t poll_ms = CST816D_POLL_MS;
    const char *key = "cst816d";

    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--i2c") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[++i], &bus);
            continue;
        }

        else if (strcmp(argv[i], "--sda") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[++i], &sda);
            continue;
        }

        else if (strcmp(argv[i], "--scl") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[++i], &scl);
            continue;
        }

        else if (strcmp(argv[i], "--poll") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[++i], &poll_ms);
            continue;
        }

        else if (strcmp(argv[i], "--baud") == 0 && i + 1 < argc)
        {
            if (!process_parse_int(argv[++i], &baudrate))
            {
                process_message(SEVERITY_ERROR, "Invalid baudrate");
                return EXIT_FAILURE;
            }

            continue;
        }

        else if (strcmp(argv[i], "--irq") == 0 && i + 1 < argc)
        {
            if (irq_selected)
            {
                process_message(SEVERITY_ERROR, "Invalid IRQ selection");
                return EXIT_FAILURE;
            }

            process_parse_int(argv[++i], &irq);
            irq_selected = true;
            irq_enabled = true;
            continue;
        }

        else if (strcmp(argv[i], "--no-irq") == 0)
        {
            if (irq_selected)
            {
                process_message(SEVERITY_ERROR, "Invalid IRQ selection");
                return EXIT_FAILURE;
            }

            irq_selected = true;
            irq_enabled = false;
            continue;
        }

        else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc)
        {
            key = argv[++i];
            continue;
        }

        else if (strcmp(argv[i], "--reset") == 0 && i + 1 < argc)
        {
            if (!process_parse_int(argv[++i], &reset))
            {
                process_message(SEVERITY_ERROR, "Invalid reset pin");
                return EXIT_FAILURE;
            }

            continue;
        }

        else if (strcmp(argv[i], "--baud") == 0 || strcmp(argv[i], "--reset") == 0)
        {
            process_message(SEVERITY_ERROR, "Missing option value");
            return EXIT_FAILURE;
        }
    }

    if (bus != 0 && bus != 1)
    {
        process_message(SEVERITY_ERROR, "Invalid I2C bus %lu", (unsigned long)bus);
        return EXIT_FAILURE;
    }

    if (!cst816d_pin_valid(bus, sda, false))
    {
        process_message(SEVERITY_ERROR, "Invalid SDA pin for I2C%lu", (unsigned long)bus);
        return EXIT_FAILURE;
    }

    if (!cst816d_pin_valid(bus, scl, true))
    {
        process_message(SEVERITY_ERROR, "Invalid SCL pin for I2C%lu", (unsigned long)bus);
        return EXIT_FAILURE;
    }

    if (reset != 99 && (reset >= NUM_BANK0_GPIOS || reset == sda || reset == scl))
    {
        process_message(SEVERITY_ERROR, "Invalid reset pin");
        return EXIT_FAILURE;
    }

    if (irq_enabled && (irq >= NUM_BANK0_GPIOS || irq == sda || irq == scl || irq == reset))
    {
        process_message(SEVERITY_ERROR, "Invalid IRQ pin %lu", (unsigned long)irq);
        return EXIT_FAILURE;
    }

    if (!irq_selected)
    {
        process_message(SEVERITY_ERROR, "Missing IRQ selection");
        return EXIT_FAILURE;
    }

    if (baudrate < CST816D_MIN_BAUD || baudrate > CST816D_MAX_BAUD)
    {
        process_message(SEVERITY_ERROR, "Invalid baudrate (Min: %lu, Max: %lu)", (unsigned long)CST816D_MIN_BAUD, (unsigned long)CST816D_MAX_BAUD);
        return EXIT_FAILURE;
    }

    if (poll_ms < 10 || poll_ms > 1000)
    {
        process_message(SEVERITY_ERROR, "Invalid poll interval (Min: 10, Max: 1000)");
        return EXIT_FAILURE;
    }

    if (strlen(key) > SHARED_KEY_SIZE - sizeof ":touch")
    {
        process_message(SEVERITY_ERROR, "Shared key too long");
        return EXIT_FAILURE;
    }

    char pressed_key[SHARED_KEY_SIZE];
    snprintf(pressed_key, sizeof pressed_key, "%s:touch", key);

    char x_key[SHARED_KEY_SIZE];
    snprintf(x_key, sizeof x_key, "%s:x", key);

    char y_key[SHARED_KEY_SIZE];
    snprintf(y_key, sizeof y_key, "%s:y", key);

    if (shared_register_result(pressed_key, SHARED_TYPE_BOOL, 0) != SHARED_OK ||
        shared_register_result(x_key, SHARED_TYPE_U16, 0) != SHARED_OK ||
        shared_register_result(y_key, SHARED_TYPE_U16, 0) != SHARED_OK)
    {
        process_message(SEVERITY_CRITICAL, "Shared key registration failed");
        return EXIT_FAILURE;
    }

    if (!kernel_bus_lock(KERNEL_BUS_I2C, bus))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    uint32_t actual_baudrate = kernel_i2c_init(bus, baudrate);
    kernel_bus_unlock(KERNEL_BUS_I2C, bus);
    if (!actual_baudrate)
    {
        process_message(SEVERITY_ERROR, "Could not initialize I2C%lu at %lu Hz", (unsigned long)bus, (unsigned long)baudrate);
        return EXIT_FAILURE;
    }

    kernel_gpio_set_function(sda, GPIO_FUNC_I2C);
    kernel_gpio_set_function(scl, GPIO_FUNC_I2C);
    kernel_gpio_pulls(sda, true, false);
    kernel_gpio_pulls(scl, true, false);

    // Reset the controller if a valid reset pin is specified
    if (reset != 99)
    {
        kernel_gpio_init(reset);
        gpio_put(reset, 1);
        gpio_set_dir(reset, GPIO_OUT);
        gpio_put(reset, 0);
        process_sleep(CST816D_START_MS);
        gpio_put(reset, 1);
    }

    struct cst816d_config config = {
        .i2c = {.hw = bus == 0 ? i2c0_hw : i2c1_hw, .restart_on_next = false},
        .bus = bus,
        .sda = sda,
        .scl = scl,
        .poll_ms = poll_ms,
        .last_write = -99,
        .last_read = -99,
    };

    if (!cst816d_init(&config))
    {
        if (!process_cancelled())
        {
            process_message(SEVERITY_ERROR, "Controller not found at 0x15 on I2C%lu (SDA=%u SCL=%u chip=0x%02x write=%d read=%d)",
                            (unsigned long)bus, (unsigned)gpio_get(sda), (unsigned)gpio_get(scl), (unsigned)config.chip, config.last_write, config.last_read);
            return EXIT_FAILURE;
        }

        return EXIT_SUCCESS;
    }

    uint32_t irq_handle = 0;
    if (irq_enabled)
    {
        kernel_gpio_init(irq);
        gpio_set_dir(irq, GPIO_IN);
        irq_handle = kernel_gpio_irq_open(irq, KERNEL_GPIO_IRQ_RISE | KERNEL_GPIO_IRQ_FALL);
        if (!irq_handle)
        {
            process_message(SEVERITY_WARNING, "IRQ pin %lu unavailable; using polling", (unsigned long)irq);
        }
    }

    bool pressed = false;
    uint16_t x = 0;
    uint16_t y = 0;

    process_message(SEVERITY_NORMAL, "[%s] I2C%lu SDA=%lu SCL=%lu Baud=%lu IRQ=%ld", key, (unsigned long)bus, (unsigned long)sda, (unsigned long)scl, (unsigned long)actual_baudrate, irq_handle ? (long)irq : -1);

    while (!process_cancelled())
    {
        bool next_pressed = pressed;
        uint16_t next_x = x;
        uint16_t next_y = y;

        if (!cst816d_sample(&config, &next_pressed, &next_x, &next_y))
        {
            if (pressed)
            {
                pressed = false;
                shared_publish_result(pressed_key, &pressed, sizeof pressed);
                process_message(SEVERITY_WARNING, "[%s] I2C read failed or bus held low", key);
            }
        }

        else
        {
            bool changed = false;
            if (next_pressed != pressed)
            {
                pressed = next_pressed;
                changed = true;
                if (!shared_publish_result(pressed_key, &pressed, sizeof pressed))
                {
                    process_message(SEVERITY_ERROR, "[%s] Failed to publish result for key %s", key, pressed_key);
                }
            }

            if (next_x != x)
            {
                x = next_x;
                changed = true;
                if (!shared_publish_result(x_key, &x, sizeof x))
                {
                    process_message(SEVERITY_ERROR, "[%s] Failed to publish result for key %s", key, x_key);
                }
            }

            if (next_y != y)
            {
                y = next_y;
                changed = true;
                if (!shared_publish_result(y_key, &y, sizeof y))
                {
                    process_message(SEVERITY_ERROR, "[%s] Failed to publish result for key %s", key, y_key);
                }
            }

            if (changed)
            {
                process_printf("Pressed: %s, X: %u, Y: %u\n", pressed ? "true" : "false", x, y);
            }
        }

        uint32_t wait_ms = pressed && config.poll_ms > CST816D_RELEASE_POLL_MS ? CST816D_RELEASE_POLL_MS : config.poll_ms;
        if (irq_handle)
        {
            kernel_gpio_irq_wait(irq_handle, wait_ms);
        }

        else
        {
            process_sleep(wait_ms);
        }
    }

    // Mark the touch as released before exiting
    pressed = false;
    shared_publish_result(pressed_key, &pressed, sizeof pressed);

    // Release the IRQ handle if it was opened
    if (irq_handle)
    {
        kernel_gpio_irq_close(irq_handle);
    }

    return EXIT_SUCCESS;
}

const struct process app_cst816d = {
    .name = "cst816d",
    .help = "Reads the CST816D touch controller and publishes touch coordinates as a shared resource.",
    .usage = "usage: cst816d\n"
             "    --irq <pin>|--no-irq (if --no-irq, polling mode will be used)\n"
             "    --key <prefix>\n"
             "    --sda <pin>\n"
             "    --scl <pin>\n"
             "    [--i2c <0|1> (Default: 0)]\n"
             "    [--baud <10000-400000> (Default: 400000hz)]\n"
             "    [--poll <10-1000> (Default: 20ms)]\n"
             "    [--reset <pin>]\n",
    .entry = main,
    .stack_size = 1024};
