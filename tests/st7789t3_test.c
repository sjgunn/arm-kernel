#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main st7789t3_main
#include "../src/apps/drivers/st7789t3.c"
#undef main

static struct spi_inst
{
    unsigned bus;
} buses[2] = {{0}, {1}};
spi_inst_t *spi0 = &buses[0];
spi_inst_t *spi1 = &buses[1];

static struct
{
    struct shared_region header;
    uint16_t pixels[240 * 320];
} storage;
static struct
{
    struct shared_view header;
    uint8_t value;
} brightness_view;

static bool stopped, bus_locked, pwm_locked, region_locked, released;
static unsigned runtime_brightness;
static bool dma_available = true;
static bool pins[NUM_BANK0_GPIOS], directions[NUM_BANK0_GPIOS], functions[NUM_BANK0_GPIOS];
static bool dc, cs = true;
static unsigned commands, pixels, waits, resets, bl_changes, pwm_wrap, pwm_divider, pwm_enabled, levels;
static unsigned dma_opens, dma_writes, dma_closes, dma_pixels, blocking16, spi_format;
static uint8_t last_command, pixel_bytes[256], command_bytes[64];
static uint32_t expected_bus, expected_baud, init_baud;
static uint16_t pwm_levels[8];
static unsigned registrations, publications;
static uint16_t published_width, published_height;
static uint8_t published_depth;
static uint8_t published_brightness;
static const char *expected_key = "st7789t3";
static char output[1024];

bool process_parse_int(const char *text, uint32_t *value)
{
    if (!text || !*text)
    {
        return false;
    }

    uint32_t parsed = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        parsed = parsed * 10 + (unsigned)(*text - '0');
    }

    *value = parsed;
    return true;
}

static void capture(uint8_t value)
{
    if (!dc)
    {
        last_command = value;
        if (commands < sizeof command_bytes)
        {
            command_bytes[commands++] = value;
        }
    }

    else if (last_command == 0x2c && pixels < sizeof pixel_bytes)
    {
        pixel_bytes[pixels++] = value;
    }
}

void gpio_init(unsigned pin)
{
    assert(pin < NUM_BANK0_GPIOS);
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert(pin < NUM_BANK0_GPIOS);
    directions[pin] = out;
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin < NUM_BANK0_GPIOS);
    pins[pin] = value;
    if (pin == 17)
    {
        cs = value;
    }

    if (pin == 16)
    {
        dc = value;
    }

    if (pin == 20)
    {
        resets++;
    }

    if (pin == 15)
    {
        bl_changes++;
    }
}

bool gpio_get(unsigned pin)
{
    return pins[pin];
}

void gpio_set_function(unsigned pin, unsigned function)
{
    assert((function == GPIO_FUNC_SPI && (pin == 18 || pin == 19)) ||
           (function == GPIO_FUNC_PWM && pin == 15));
    functions[pin] = true;
}

void gpio_pull_down(unsigned pin)
{
    (void)pin;
}

void gpio_pull_up(unsigned pin)
{
    (void)pin;
}

bool kernel_bus_lock(enum kernel_bus bus, unsigned index)
{
    if (bus == KERNEL_BUS_SPI)
    {
        assert(index == expected_bus && !bus_locked);
        bus_locked = true;
    }

    else
    {
        assert(bus == KERNEL_BUS_PWM && index == 7 && !pwm_locked);
        pwm_locked = true;
    }

    return true;
}

bool kernel_bus_unlock(enum kernel_bus bus, unsigned index)
{
    if (bus == KERNEL_BUS_SPI)
    {
        assert(index == expected_bus && bus_locked);
        bus_locked = false;
    }

    else
    {
        assert(bus == KERNEL_BUS_PWM && index == 7 && pwm_locked);
        pwm_locked = false;
    }

    return true;
}

uint32_t kernel_spi_init(unsigned bus, uint32_t baudrate)
{
    assert(bus_locked && bus == expected_bus);
    init_baud = baudrate;
    return baudrate;
}

void spi_set_format(spi_inst_t *spi, unsigned bits, unsigned cpol, unsigned cpha, unsigned order)
{
    assert(bus_locked && spi == (expected_bus ? spi1 : spi0) &&
           (bits == 8 || bits == 16) && cpol == SPI_CPOL_0 && cpha == SPI_CPHA_0 && order == SPI_MSB_FIRST);
    spi_format = bits;
}

bool spi_is_busy(spi_inst_t *spi)
{
    assert(spi == (expected_bus ? spi1 : spi0));
    return false;
}

int spi_write_blocking(spi_inst_t *spi, const uint8_t *data, size_t length)
{
    assert(bus_locked && spi == (expected_bus ? spi1 : spi0) && !cs);
    assert(spi_format == 8);
    for (size_t i = 0; i < length; i++)
    {
        capture(data[i]);
    }

    return (int)length;
}

int spi_write16_blocking(spi_inst_t *spi, const uint16_t *data, size_t length)
{
    assert(bus_locked && spi == (expected_bus ? spi1 : spi0) && !cs && spi_format == 16);
    blocking16++;
    for (size_t i = 0; i < length; i++)
    {
        capture(data[i] >> 8);
        capture(data[i] & 0xff);
    }

    return (int)length;
}

uint32_t kernel_spi_dma_open(unsigned bus)
{
    assert(bus == expected_bus);
    dma_opens++;
    return dma_available ? bus + 1 : 0;
}

bool kernel_spi_dma_write(uint32_t handle, const uint16_t *data, size_t length)
{
    assert(handle == expected_bus + 1 && bus_locked && region_locked && !cs && spi_format == 16);
    assert(data >= storage.header.pixels && data + length <= storage.header.pixels + 240 * 320);
    dma_writes++;
    dma_pixels += length;
    for (size_t i = 0; i < length; i++)
    {
        capture(data[i] >> 8);
        capture(data[i] & 0xff);
    }

    return true;
}

bool kernel_spi_dma_close(uint32_t handle)
{
    assert(handle == expected_bus + 1);
    dma_closes++;
    return true;
}

unsigned pwm_gpio_to_slice_num(unsigned pin)
{
    assert(pin == 15);
    return pin / 2;
}

unsigned pwm_gpio_to_channel(unsigned pin)
{
    assert(pin == 15);
    return pin % 2;
}

void pwm_set_wrap(unsigned slice, uint16_t wrap)
{
    assert(pwm_locked && slice == 7);
    pwm_wrap = wrap;
}

void pwm_set_clkdiv_int_frac(unsigned slice, uint8_t divider, uint8_t fraction)
{
    assert(pwm_locked && slice == 7 && divider && !fraction);
    pwm_divider = divider;
}

void pwm_set_chan_level(unsigned slice, unsigned channel, uint16_t level)
{
    assert(slice == 7 && channel == 1 && levels < sizeof pwm_levels / sizeof pwm_levels[0]);
    pwm_levels[levels++] = level;
}

void pwm_set_enabled(unsigned slice, bool enabled)
{
    assert(pwm_locked && slice == 7 && enabled);
    pwm_enabled++;
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    assert(!max_len);
    char width_key[SHARED_KEY_SIZE], height_key[SHARED_KEY_SIZE], depth_key[SHARED_KEY_SIZE], brightness_key[SHARED_KEY_SIZE];
    snprintf(width_key, sizeof width_key, "%s:width", expected_key);
    snprintf(height_key, sizeof height_key, "%s:height", expected_key);
    snprintf(depth_key, sizeof depth_key, "%s:bitdepth", expected_key);
    snprintf(brightness_key, sizeof brightness_key, "%s:brightness", expected_key);
    if (strcmp(key, width_key) == 0 || strcmp(key, height_key) == 0)
    {
        assert(type == SHARED_TYPE_U16);
    }

    else
    {
        assert((strcmp(key, depth_key) == 0 || strcmp(key, brightness_key) == 0) && type == SHARED_TYPE_U8);
    }

    registrations++;
    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    char width_key[SHARED_KEY_SIZE], height_key[SHARED_KEY_SIZE], depth_key[SHARED_KEY_SIZE], brightness_key[SHARED_KEY_SIZE];
    snprintf(width_key, sizeof width_key, "%s:width", expected_key);
    snprintf(height_key, sizeof height_key, "%s:height", expected_key);
    snprintf(depth_key, sizeof depth_key, "%s:bitdepth", expected_key);
    snprintf(brightness_key, sizeof brightness_key, "%s:brightness", expected_key);
    if (strcmp(key, width_key) == 0)
    {
        assert(len == sizeof published_width);
        memcpy(&published_width, value, len);
    }

    else if (strcmp(key, height_key) == 0)
    {
        assert(len == sizeof published_height);
        memcpy(&published_height, value, len);
    }

    else if (strcmp(key, depth_key) == 0)
    {
        assert(len == sizeof published_depth);
        memcpy(&published_depth, value, len);
    }

    else
    {
        assert(strcmp(key, brightness_key) == 0 && len == sizeof published_brightness);
        memcpy(&published_brightness, value, len);
        brightness_view.header.sequence++;
        brightness_view.value = published_brightness;
        brightness_view.header.count++;
        brightness_view.header.len = len;
        brightness_view.header.sequence++;
    }

    publications++;
    return SHARED_OK;
}

const struct shared_view *shared_lookup(const char *key)
{
    char brightness_key[SHARED_KEY_SIZE];
    snprintf(brightness_key, sizeof brightness_key, "%s:brightness", expected_key);
    assert(strcmp(key, brightness_key) == 0);
    return &brightness_view.header;
}

struct shared_region *shared_region_claim(const char *name, uint32_t width, uint32_t height)
{
    assert(name && *name && width && height && !region_locked);
    memset(&storage, 0, sizeof storage);
    storage.header.width = width;
    storage.header.height = height;
    storage.header.stride = ((width * 2 + 31) / 32) * 32;
    storage.header.format = SHARED_REGION_RGB565;
    storage.header.active = 1;
    storage.header.generation = 1;
    storage.header.brightness = 255;
    return &storage.header;
}

bool kernel_mutex_lock_cancelable(struct kernel_mutex *mutex)
{
    assert(mutex == &storage.header.mutex && !region_locked);
    region_locked = true;
    return true;
}

void kernel_mutex_unlock(struct kernel_mutex *mutex)
{
    assert(mutex == &storage.header.mutex && region_locked);
    region_locked = false;
}

bool shared_region_release(struct shared_region *region)
{
    assert(region == &storage.header && !region_locked);
    region->active = 0;
    released = true;
    return true;
}

bool process_cancelled(void)
{
    return stopped;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 1 || ms == 10 || ms == 120);
    if (ms == 10 && storage.header.active)
    {
        if (waits++ && runtime_brightness)
        {
            stopped = true;
        }

        else if (runtime_brightness)
        {
            if (runtime_brightness == 1)
            {
                assert(shared_region_set_brightness(&storage.header, 128));
            }

            else
            {
                char key[SHARED_KEY_SIZE];
                snprintf(key, sizeof key, "%s:brightness", expected_key);
                uint8_t value = 64;
                assert(shared_publish_result(key, &value, sizeof value) == SHARED_OK);
            }
        }

        else
        {
            stopped = true;
        }
    }
}

void process_print(const char *text)
{
    assert(strlen(output) + strlen(text) < sizeof output);
    strcat(output, text);
}

void process_message(enum severity severity, const char *format, ...)
{
    (void)severity;
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
}

static void reset(void)
{
    stopped = released = region_locked = bus_locked = pwm_locked = false;
    runtime_brightness = 0;
    memset(pins, 0, sizeof pins);
    memset(directions, 0, sizeof directions);
    memset(functions, 0, sizeof functions);
    memset(command_bytes, 0, sizeof command_bytes);
    memset(pixel_bytes, 0, sizeof pixel_bytes);
    output[0] = '\0';
    dc = false;
    cs = true;
    commands = pixels = waits = resets = bl_changes = pwm_wrap = pwm_divider = pwm_enabled = levels = 0;
    dma_opens = dma_writes = dma_closes = dma_pixels = blocking16 = spi_format = 0;
    dma_available = true;
    registrations = publications = 0;
    published_width = published_height = published_depth = 0;
    published_brightness = 0;
    memset(&brightness_view, 0, sizeof brightness_view);
    brightness_view.header.type = SHARED_TYPE_U8;
    brightness_view.header.max_len = 1;
    expected_key = "st7789t3";
    last_command = 0;
    init_baud = 0;
}

int main(void)
{
    reset();
    char *invalid[] = {"st7789t3", "--mosi", "19"};
    assert(st7789t3_main(3, invalid) == EXIT_FAILURE && strstr(output, "usage:"));
    output[0] = '\0';
    char *unknown[] = {"st7789t3", "--unknown"};
    assert(st7789t3_main(2, unknown) == EXIT_FAILURE);
    output[0] = '\0';
    char *invalid_pins[] = {"st7789t3", "--din", "15", "--clk", "17", "--dc", "18", "--cs", "19"};
    assert(st7789t3_main(sizeof invalid_pins / sizeof invalid_pins[0], invalid_pins) == EXIT_FAILURE);
    output[0] = '\0';
    char *bitbang[] = {"st7789t3", "--bitbang"};
    assert(st7789t3_main(2, bitbang) == EXIT_FAILURE);

    char *hardware[] = {"st7789t3", "--spi", "0", "--mosi", "19", "--sclk", "18", "--cs", "17",
                        "--dc", "16", "--bl", "15", "--reset", "20", "--width", "4", "--height", "2",
                        "--baud", "1000000", "--brightness", "200", "--test"};
    reset();
    expected_bus = 0;
    expected_baud = 1000000;
    runtime_brightness = 1;
    assert(st7789t3_main(sizeof hardware / sizeof hardware[0], hardware) == EXIT_SUCCESS);
    assert(init_baud == expected_baud && functions[18] && functions[19] && released && !bus_locked);
    assert(commands && command_bytes[0] == 0x11 && command_bytes[commands - 3] == 0x2a);
    assert(pixels == 16 && pixel_bytes[0] == 0xf8 && pixel_bytes[1] == 0 && pixel_bytes[2] == 0x00 && pixel_bytes[3] == 0x1f);
    assert(resets == 3 && bl_changes == 1 && cs && !region_locked);
    assert(pwm_wrap == 255 && pwm_divider && pwm_enabled == 1 && functions[15] && !pwm_locked);
    assert(levels == 4 && pwm_levels[0] == 0 && pwm_levels[1] == 200 && pwm_levels[2] == 128 && pwm_levels[3] == 0);
    assert(registrations == 4 && publications == 5 && published_width == 4 && published_height == 2 &&
           published_depth == 16 && published_brightness == 128);
    assert(storage.header.frames == 1);
    assert(dma_opens == 1 && dma_writes == 2 && dma_pixels == 8 && dma_closes == 1 && !blocking16);

    char *rotated[] = {"st7789t3", "--mosi", "19", "--sclk", "18", "--cs", "17", "--dc", "16",
                       "--width", "4", "--height", "2", "--rotation", "90", "--key", "lcd", "--test"};
    reset();
    expected_key = "lcd";
    assert(st7789t3_main(sizeof rotated / sizeof rotated[0], rotated) == EXIT_SUCCESS);
    assert(storage.header.width == 2 && storage.header.height == 4 && storage.header.stride == 32);
    assert(init_baud == ST7789_DEFAULT_BAUD && functions[18] && functions[19]);
    assert(pixels == 16 && pixel_bytes[0] == 0xf8 && pixel_bytes[1] == 0 && pixel_bytes[2] == 0xf8);
    assert(released && cs && !region_locked && published_width == 2 && published_height == 4);
    assert(!levels && !pwm_enabled);
    assert(dma_opens == 1 && dma_writes == 4 && dma_pixels == 8 && dma_closes == 1);

    char *blocking[] = {"st7789t3", "--mosi", "19", "--sclk", "18", "--cs", "17", "--dc", "16",
                        "--width", "4", "--height", "2", "--no-dma", "--test"};
    reset();
    assert(st7789t3_main(sizeof blocking / sizeof blocking[0], blocking) == EXIT_SUCCESS);
    assert(!dma_opens && blocking16 == 2 && pixels == 16 && released);

    char *contiguous[] = {"st7789t3", "--mosi", "19", "--sclk", "18", "--cs", "17", "--dc", "16",
                          "--width", "16", "--height", "2", "--test"};
    reset();
    assert(st7789t3_main(sizeof contiguous / sizeof contiguous[0], contiguous) == EXIT_SUCCESS);
    assert(dma_opens == 1 && dma_writes == 1 && dma_pixels == 32 && dma_closes == 1);

    char *external[] = {"st7789t3", "--mosi", "19", "--sclk", "18", "--cs", "17", "--dc", "16",
                        "--bl", "15", "--width", "4", "--height", "2", "--brightness", "200"};
    reset();
    runtime_brightness = 2;
    assert(st7789t3_main(sizeof external / sizeof external[0], external) == EXIT_SUCCESS);
    assert(levels == 4 && pwm_levels[0] == 0 && pwm_levels[1] == 200 && pwm_levels[2] == 64 && pwm_levels[3] == 0);
    assert(publications == 5 && published_brightness == 64);

    struct st7789_config active_low = {.bl = 15, .bl_low = true};
    reset();
    backlight(&active_low, 0);
    backlight(&active_low, 128);
    backlight(&active_low, 255);
    assert(levels == 3 && pwm_levels[0] == 256 && pwm_levels[1] == 128 && pwm_levels[2] == 0);
    puts("st7789t3 tests passed");
}
