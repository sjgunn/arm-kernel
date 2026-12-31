#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "../../process.h"

#define ST7789_PIN_NONE 99
#define ST7789_DEFAULT_BAUD 20000000
#define ST7789_DEFAULT_POLL 10

const struct process app_st7789t3;

struct st7789_config
{
    uint32_t bus;
    uint32_t mosi;
    uint32_t clk;
    uint32_t cs;
    uint32_t dc;
    uint32_t reset;
    uint32_t bl;
    uint32_t baud;
    uint32_t width;
    uint32_t height;
    uint32_t rotation;
    uint32_t brightness;
    uint32_t poll;
    uint32_t dma;
    bool invert;
    bool bl_low;
    bool brightness_set;
    bool no_dma;
    bool test;
    const char *key;
};

static bool pin_valid(uint32_t pin)
{
    return pin < NUM_BANK0_GPIOS;
}

static bool spi_pin_valid(uint32_t bus, uint32_t pin, uint32_t role)
{
    return pin_valid(pin) && ((pin / 8) & 1u) == bus && (pin % 4) == role;
}

static bool pins_distinct(const struct st7789_config *config)
{
    uint32_t pins[] = {config->mosi, config->clk, config->cs, config->dc, config->reset, config->bl};
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; i++)
    {
        if (pins[i] == ST7789_PIN_NONE)
        {
            continue;
        }

        if (!pin_valid(pins[i]))
        {
            return false;
        }

        for (unsigned j = 0; j < i; j++)
        {
            if (pins[i] == pins[j])
            {
                return false;
            }
        }
    }

    return pin_valid(config->mosi) && pin_valid(config->clk) && pin_valid(config->cs) && pin_valid(config->dc);
}

static bool option(const char *text, const char *name, const char *alias)
{
    return strcmp(text, name) == 0 || (alias && strcmp(text, alias) == 0);
}

static bool key_valid(const char *key)
{
    if (!key || !*key || strlen(key) + sizeof ":brightness" > SHARED_KEY_SIZE)
    {
        return false;
    }

    for (; *key; key++)
    {
        if ((unsigned char)*key < 0x20 || (unsigned char)*key > 0x7e)
        {
            return false;
        }
    }

    return true;
}

static const struct shared_view *publish_info(const char *key, const char *brightness_key, uint16_t width, uint16_t height, uint8_t brightness)
{
    char width_key[SHARED_KEY_SIZE], height_key[SHARED_KEY_SIZE], depth_key[SHARED_KEY_SIZE];
    snprintf(width_key, sizeof width_key, "%s:width", key);
    snprintf(height_key, sizeof height_key, "%s:height", key);
    snprintf(depth_key, sizeof depth_key, "%s:bitdepth", key);
    uint8_t depth = 16;
    if (shared_register_result(width_key, SHARED_TYPE_U16, 0) != SHARED_OK ||
        shared_register_result(height_key, SHARED_TYPE_U16, 0) != SHARED_OK ||
        shared_register_result(depth_key, SHARED_TYPE_U8, 0) != SHARED_OK ||
        shared_register_result(brightness_key, SHARED_TYPE_U8, 0) != SHARED_OK ||
        shared_publish_result(width_key, &width, sizeof width) != SHARED_OK ||
        shared_publish_result(height_key, &height, sizeof height) != SHARED_OK ||
        shared_publish_result(depth_key, &depth, sizeof depth) != SHARED_OK ||
        shared_publish_result(brightness_key, &brightness, sizeof brightness) != SHARED_OK)
    {
        process_message(SEVERITY_ERROR, "ST7789T3: shared display information registration or publication failed");
        return NULL;
    }

    const struct shared_view *view = shared_lookup(brightness_key);
    if (!view)
    {
        process_message(SEVERITY_ERROR, "ST7789T3: brightness lookup failed");
    }

    return view;
}

static bool parse(int argc, char **argv, struct st7789_config *config)
{
    for (int i = 1; i < argc; i++)
    {
        uint32_t *number = NULL;
        if (option(argv[i], "--spi", NULL))
        {
            number = &config->bus;
        }

        else if (option(argv[i], "--mosi", "--din"))
        {
            number = &config->mosi;
        }

        else if (option(argv[i], "--sclk", "--clk"))
        {
            number = &config->clk;
        }

        else if (option(argv[i], "--cs", NULL))
        {
            number = &config->cs;
        }

        else if (option(argv[i], "--dc", NULL))
        {
            number = &config->dc;
        }

        else if (option(argv[i], "--reset", "--rst"))
        {
            number = &config->reset;
        }

        else if (option(argv[i], "--bl", "--backlight"))
        {
            number = &config->bl;
        }

        else if (option(argv[i], "--brightness", NULL))
        {
            number = &config->brightness;
            config->brightness_set = true;
        }

        else if (option(argv[i], "--baud", NULL))
        {
            number = &config->baud;
        }

        else if (option(argv[i], "--poll", NULL))
        {
            number = &config->poll;
        }

        else if (option(argv[i], "--width", NULL))
        {
            number = &config->width;
        }

        else if (option(argv[i], "--height", NULL))
        {
            number = &config->height;
        }

        else if (option(argv[i], "--rotation", NULL))
        {
            number = &config->rotation;
        }

        else if (option(argv[i], "--key", NULL))
        {
            if (i + 1 >= argc || !argv[i + 1][0])
            {
                return false;
            }

            config->key = argv[++i];
            continue;
        }

        else if (option(argv[i], "--no-invert", NULL))
        {
            config->invert = false;
            continue;
        }

        else if (option(argv[i], "--no-dma", NULL))
        {
            config->no_dma = true;
            continue;
        }

        else if (option(argv[i], "--bl-active-low", NULL))
        {
            config->bl_low = true;
            continue;
        }

        else if (option(argv[i], "--test", NULL))
        {
            config->test = true;
            continue;
        }

        else
        {
            return false;
        }

        if (i + 1 >= argc || !process_parse_int(argv[i + 1], number))
        {
            return false;
        }

        if ((number == &config->baud && !*number) ||
            ((number == &config->reset || number == &config->bl) && *number == ST7789_PIN_NONE))
        {
            return false;
        }

        i++;
    }

    if (config->bus > 1 || !pins_distinct(config) || !config->width || !config->height ||
        config->width > SHARED_REGION_MAX_WIDTH || config->height > SHARED_REGION_MAX_HEIGHT ||
        config->rotation > 270 || config->rotation % 90 || (config->baud && config->baud < 1000) ||
        config->brightness > 255 || (config->brightness_set && config->bl == ST7789_PIN_NONE) ||
        !config->poll || config->poll > 1000 || !key_valid(config->key) ||
        !spi_pin_valid(config->bus, config->mosi, 3) || !spi_pin_valid(config->bus, config->clk, 2))
    {
        return false;
    }

    uint32_t width = config->width, height = config->height;
    if (config->rotation == 90 || config->rotation == 270)
    {
        width = config->height;
        height = config->width;
    }

    uint32_t stride = ((width * 2 + 31) / 32) * 32;
    if (stride * height > SHARED_REGION_CAPACITY)
    {
        return false;
    }

    return true;
}

static spi_inst_t *spi_instance(const struct st7789_config *config)
{
    return config->bus == 0 ? spi0 : spi1;
}

static void output_pin(uint32_t pin, bool value)
{
    if (pin != ST7789_PIN_NONE)
    {
        kernel_gpio_init(pin);
        gpio_put(pin, value);
        gpio_set_dir(pin, GPIO_OUT);
    }
}

static void backlight(const struct st7789_config *config, uint32_t brightness)
{
    if (config->bl != ST7789_PIN_NONE)
    {
        uint32_t level = brightness == 255 ? 256 : brightness;
        if (config->bl_low)
        {
            level = brightness == 0 ? 256 : brightness == 255 ? 0
                                                              : 256 - brightness;
        }

        pwm_set_chan_level(pwm_gpio_to_slice_num(config->bl), pwm_gpio_to_channel(config->bl), level);
    }
}

static bool backlight_init(const struct st7789_config *config)
{
    if (config->bl == ST7789_PIN_NONE)
    {
        return true;
    }

    uint32_t slice = pwm_gpio_to_slice_num(config->bl);
    if (!kernel_bus_lock(KERNEL_BUS_PWM, slice))
    {
        return false;
    }

    uint32_t divider = kernel_clock_hz() / (256u * 10000u);
    if (!divider)
    {
        divider = 1;
    }

    if (divider > 255)
    {
        divider = 255;
    }

    pwm_set_wrap(slice, 255);
    pwm_set_clkdiv_int_frac(slice, divider, 0);
    backlight(config, 0);
    pwm_set_enabled(slice, true);
    kernel_bus_unlock(KERNEL_BUS_PWM, slice);
    kernel_gpio_set_function(config->bl, GPIO_FUNC_PWM);
    return true;
}

static void write_bytes(const struct st7789_config *config, const uint8_t *data, size_t length)
{
    spi_write_blocking(spi_instance(config), data, length);
}

static void flush_spi(const struct st7789_config *config)
{
    while (spi_is_busy(spi_instance(config)))
    {
    }
}

static bool begin(const struct st7789_config *config)
{
    if (!kernel_bus_lock(KERNEL_BUS_SPI, config->bus))
    {
        return false;
    }

    spi_set_format(spi_instance(config), 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_put(config->cs, 0);
    return true;
}

static void end(const struct st7789_config *config)
{
    flush_spi(config);
    spi_set_format(spi_instance(config), 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_put(config->cs, 1);
    kernel_bus_unlock(KERNEL_BUS_SPI, config->bus);
}

static void command_locked(const struct st7789_config *config, uint8_t command, const uint8_t *data, size_t length)
{
    flush_spi(config);
    gpio_put(config->dc, 0);
    write_bytes(config, &command, 1);
    if (length)
    {
        flush_spi(config);
        gpio_put(config->dc, 1);
        write_bytes(config, data, length);
    }
}

static bool command(const struct st7789_config *config, uint8_t value, const uint8_t *data, size_t length)
{
    if (!begin(config))
    {
        return false;
    }

    command_locked(config, value, data, length);
    end(config);
    return true;
}

static bool initialize(const struct st7789_config *config)
{
    if (config->reset != ST7789_PIN_NONE)
    {
        gpio_put(config->reset, 0);
        process_sleep(1);
        gpio_put(config->reset, 1);
        process_sleep(120);
    }

    else if (!command(config, 0x01, NULL, 0))
    {
        return false;
    }

    else
    {
        process_sleep(120);
    }

    if (!command(config, 0x11, NULL, 0))
    {
        return false;
    }

    process_sleep(120);
    static const uint8_t madctl[] = {0x08, 0x28, 0xc8, 0xa8};
    uint8_t direction = madctl[config->rotation / 90];
    uint8_t format = 0x55;
    uint8_t unlock[] = {0xc3};
    uint8_t unlock2[] = {0x96};
    uint8_t gate[] = {0x01};
    uint8_t gate2[] = {0xc6};
    uint8_t power[] = {0x80, 0x45};
    uint8_t power2[] = {0x13};
    uint8_t power3[] = {0xa7};
    uint8_t vcom[] = {0x0a};
    uint8_t control[] = {0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33};
    uint8_t gamma_positive[] = {0xd0, 0x08, 0x0f, 0x06, 0x06, 0x33, 0x30, 0x33, 0x47, 0x17, 0x13, 0x13, 0x2b, 0x31};
    uint8_t gamma_negative[] = {0xd0, 0x0a, 0x11, 0x0b, 0x09, 0x07, 0x2f, 0x33, 0x47, 0x38, 0x15, 0x16, 0x2c, 0x32};
    uint8_t lock[] = {0x3c};
    uint8_t lock2[] = {0x69};
    if (!command(config, 0x36, &direction, 1) ||
        !command(config, 0x3a, &format, 1) ||
        !command(config, 0xf0, unlock, sizeof unlock) ||
        !command(config, 0xf0, unlock2, sizeof unlock2) ||
        !command(config, 0xb4, gate, sizeof gate) ||
        !command(config, 0xb7, gate2, sizeof gate2) ||
        !command(config, 0xc0, power, sizeof power) ||
        !command(config, 0xc1, power2, sizeof power2) ||
        !command(config, 0xc2, power3, sizeof power3) ||
        !command(config, 0xc5, vcom, sizeof vcom) ||
        !command(config, 0xe8, control, sizeof control) ||
        !command(config, 0xe0, gamma_positive, sizeof gamma_positive) ||
        !command(config, 0xe1, gamma_negative, sizeof gamma_negative) ||
        !command(config, 0xf0, lock, sizeof lock) ||
        !command(config, 0xf0, lock2, sizeof lock2))
    {
        return false;
    }

    if (!command(config, config->invert ? 0x21 : 0x20, NULL, 0) ||
        !command(config, 0x29, NULL, 0))
    {
        return false;
    }

    return true;
}

static bool send_rect(const struct st7789_config *config, struct shared_region *region, const struct shared_region_rect *rect)
{
    if (!begin(config))
    {
        return false;
    }

    uint16_t xend = rect->x + rect->width - 1;
    uint16_t yend = rect->y + rect->height - 1;
    uint8_t columns[] = {rect->x >> 8, rect->x & 0xff, xend >> 8, xend & 0xff};
    uint8_t rows[] = {rect->y >> 8, rect->y & 0xff, yend >> 8, yend & 0xff};
    command_locked(config, 0x2a, columns, sizeof columns);
    command_locked(config, 0x2b, rows, sizeof rows);
    command_locked(config, 0x2c, NULL, 0);
    flush_spi(config);
    gpio_put(config->dc, 1);
    spi_set_format(spi_instance(config), 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    bool sent = true;
    if (rect->x == 0 && rect->width == region->width && region->stride == region->width * 2)
    {
        const uint16_t *data = shared_region_pixel(region, 0, rect->y);
        size_t pixels = rect->width * rect->height;
        sent = config->dma ? kernel_spi_dma_write(config->dma, data, pixels) : spi_write16_blocking(spi_instance(config), data, pixels) == (int)pixels;
    }

    else
    {
        for (uint32_t y = 0; y < rect->height && sent; y++)
        {
            const uint16_t *data = shared_region_pixel(region, rect->x, rect->y + y);
            sent = config->dma ? kernel_spi_dma_write(config->dma, data, rect->width) : spi_write16_blocking(spi_instance(config), data, rect->width) == (int)rect->width;
        }
    }

    end(config);
    return sent;
}

static void test_pattern(struct shared_region *region)
{
    static const uint16_t colors[] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0xf81f, 0x07ff, 0xffff, 0x0000};
    for (uint32_t y = 0; y < region->height; y++)
    {
        for (uint32_t x = 0; x < region->width; x++)
        {
            *shared_region_pixel(region, x, y) = colors[x * 8 / region->width];
        }
    }
}

static int main(int argc, char **argv)
{
    struct st7789_config config = {
        .bus = 0,
        .mosi = ST7789_PIN_NONE,
        .clk = ST7789_PIN_NONE,
        .cs = ST7789_PIN_NONE,
        .dc = ST7789_PIN_NONE,
        .reset = ST7789_PIN_NONE,
        .bl = ST7789_PIN_NONE,
        .width = 240,
        .height = 320,
        .brightness = 255,
        .poll = ST7789_DEFAULT_POLL,
        .invert = true,
        .key = "st7789t3",
    };
    if (!parse(argc, argv, &config))
    {
        process_print(app_st7789t3.usage);
        return EXIT_FAILURE;
    }

    if (!config.baud)
    {
        config.baud = ST7789_DEFAULT_BAUD;
    }

    if (!kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
    {
        return EXIT_FAILURE;
    }

    uint32_t actual = kernel_spi_init(config.bus, config.baud);
    kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
    if (!actual)
    {
        process_message(SEVERITY_ERROR, "ST7789T3: invalid SPI baud rate");
        return EXIT_FAILURE;
    }

    config.baud = actual;
    kernel_gpio_set_function(config.mosi, GPIO_FUNC_SPI);
    kernel_gpio_set_function(config.clk, GPIO_FUNC_SPI);

    output_pin(config.cs, true);
    output_pin(config.dc, false);
    output_pin(config.reset, true);
    output_pin(config.bl, config.bl_low);
    if (!backlight_init(&config))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (!initialize(&config))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (!config.no_dma)
    {
        config.dma = kernel_spi_dma_open(config.bus);
        if (!config.dma)
        {
            process_message(SEVERITY_WARNING, "ST7789T3: DMA unavailable; using blocking SPI");
        }
    }

    uint32_t width = config.width, height = config.height;
    if (config.rotation == 90 || config.rotation == 270)
    {
        width = config.height;
        height = config.width;
    }

    struct shared_region *region = shared_region_claim(config.key, width, height);
    if (!region)
    {
        process_message(SEVERITY_ERROR, "ST7789T3: shared region unavailable or too large");
        backlight(&config, 0);
        if (config.dma)
        {
            kernel_spi_dma_close(config.dma);
        }

        return EXIT_FAILURE;
    }

    char brightness_key[SHARED_KEY_SIZE];
    snprintf(brightness_key, sizeof brightness_key, "%s:brightness", config.key);
    const struct shared_view *brightness_view = publish_info(config.key, brightness_key, width, height, config.brightness);
    if (!brightness_view)
    {
        shared_region_release(region);
        backlight(&config, 0);
        if (config.dma)
        {
            kernel_spi_dma_close(config.dma);
        }

        return EXIT_FAILURE;
    }

    if (!shared_region_lock(region))
    {
        shared_region_release(region);
        backlight(&config, 0);
        if (config.dma)
        {
            kernel_spi_dma_close(config.dma);
        }

        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    memset(region->pixels, 0, region->stride * height);
    if (config.test)
    {
        test_pattern(region);
    }

    struct shared_region_rect full = {.width = width, .height = height};
    bool dirty = shared_region_dirty(region, &full);
    shared_region_set_brightness(region, config.brightness);
    shared_region_unlock(region);
    if (!dirty)
    {
        shared_region_release(region);
        backlight(&config, 0);
        if (config.dma)
        {
            kernel_spi_dma_close(config.dma);
        }

        return EXIT_FAILURE;
    }

    process_message(SEVERITY_NORMAL, "[%s] %lux%lu rotation=%lu SPI%lu %lu Hz %s",
                    config.key, (unsigned long)width, (unsigned long)height, (unsigned long)config.rotation,
                    (unsigned long)config.bus, (unsigned long)config.baud, config.dma ? "DMA" : "blocking");
    uint32_t brightness = 256;
    uint32_t last_region_brightness = config.brightness;
    uint32_t last_count = 0;
    struct shared_region_rect rect;
    while (!process_cancelled())
    {
        uint8_t value;
        size_t length;
        uint32_t count;
        if (!shared_view_read_count(brightness_view, &value, sizeof value, &length, &count))
        {
            process_message(SEVERITY_ERROR, "[%s] brightness read failed", config.key);
            break;
        }

        if (length == sizeof value && count != last_count)
        {
            shared_region_set_brightness(region, value);
            last_region_brightness = value;
            last_count = count;
        }

        uint32_t current = shared_region_brightness(region);
        if (current != last_region_brightness)
        {
            uint8_t updated = current;
            if (shared_publish_result(brightness_key, &updated, sizeof updated) != SHARED_OK)
            {
                process_message(SEVERITY_ERROR, "[%s] brightness publication failed", config.key);
            }

            else if (shared_view_read_count(brightness_view, &value, sizeof value, &length, &count) && length == sizeof value)
            {
                last_count = count;
                if (value != current)
                {
                    shared_region_set_brightness(region, value);
                    current = value;
                }
            }

            last_region_brightness = current;
        }

        if (current != brightness)
        {
            backlight(&config, current);
            brightness = current;
        }

        if (shared_region_take_dirty(region, &rect))
        {
            if (!shared_region_lock(region))
            {
                break;
            }

            bool sent = send_rect(&config, region, &rect);
            shared_region_unlock(region);
            if (!sent)
            {
                break;
            }

            if (rect.width == region->width && rect.height == region->height)
            {
                __atomic_fetch_add(&region->frames, 1, __ATOMIC_RELEASE);
            }

            continue;
        }

        process_sleep(config.poll);
    }

    shared_region_release(region);
    backlight(&config, 0);
    if (config.dma)
    {
        kernel_spi_dma_close(config.dma);
    }

    return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
}

const struct process app_st7789t3 = {
    .name = "st7789t3",
    .help = "Drive an ST7789T3 SPI display and publish a writable RGB565 region",
    .usage = "usage: st7789t3\n"
             "    --mosi <pin> (alias --din)\n"
             "    --sclk <pin> (alias --clk)\n"
             "    --cs <pin>\n"
             "    --dc <pin>\n"
             "    [--spi <0|1> (default 0)]\n"
             "    [--reset <pin> (alias --rst)]\n"
             "    [--bl <pin> (alias --backlight)]\n"
             "    [--bl-active-low]\n"
             "    [--brightness <0-255> (default 255)]\n"
             "    [--baud <hz> (default 20000000)]\n"
             "    [--width <pixels> (default 240)]\n"
             "    [--height <pixels> (default 320)]\n"
             "    [--rotation <0|90|180|270> (default 0)]\n"
             "    [--key <name> (default st7789t3)]\n"
             "    [--poll <1-1000 ms> (default 10)]\n"
             "    [--no-invert]\n"
             "    [--no-dma]\n"
             "    [--test]\n",
    .singleton = true,
    .entry = main,
};
