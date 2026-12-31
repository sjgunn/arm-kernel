#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "../../helper.h"
#include "../../process.h"
#include "mcp3008.h"

#define MCP_PIN_NONE 99
#define MCP_CHANNELS 8
#define MCP_DEFAULT_BAUD 1000000
#define MCP_DEFAULT_RATE 10
#define MCP_MAX_RATE 200000
#define MCP_BURST_CONVERSIONS 128

const struct process app_mcp3008;

struct mcp_config
{
    spi_inst_t *spi;
    uint32_t bus;
    uint32_t mosi;
    uint32_t miso;
    uint32_t clk;
    uint32_t cs;
    uint32_t baud;
    uint32_t mask;
    uint32_t rate;
    uint32_t publish_rate;
    bool baud_set;
    const char *key;
    struct mcp3008_ring *ring;
};

static bool option(const char *text, const char *name, const char *alias)
{
    return strcmp(text, name) == 0 || (alias && strcmp(text, alias) == 0);
}

static bool parse_mask(const char *text, uint32_t *mask)
{
    if (!text || !*text)
    {
        return false;
    }

    unsigned base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        base = 16;
        text += 2;
    }

    else if (text[0] == '0' && (text[1] == 'b' || text[1] == 'B'))
    {
        base = 2;
        text += 2;
    }

    if (!*text)
    {
        return false;
    }

    uint32_t value = 0;
    for (; *text; text++)
    {
        unsigned digit;
        if (*text >= '0' && *text <= '9')
        {
            digit = *text - '0';
        }

        else if (*text >= 'a' && *text <= 'f')
        {
            digit = *text - 'a' + 10;
        }

        else if (*text >= 'A' && *text <= 'F')
        {
            digit = *text - 'A' + 10;
        }

        else
        {
            return false;
        }

        if (digit >= base || value > (UINT32_MAX - digit) / base)
        {
            return false;
        }

        value = value * base + digit;
    }

    if (!value || value > 0xff)
    {
        return false;
    }

    *mask = value;
    return true;
}

static bool spi_pin_valid(uint32_t bus, uint32_t pin, uint32_t role)
{
    return pin < NUM_BANK0_GPIOS && ((pin / 8) & 1u) == bus && (pin % 4) == role;
}

static bool parse(int argc, char **argv, struct mcp_config *config)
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

        else if (option(argv[i], "--miso", "--dout"))
        {
            number = &config->miso;
        }

        else if (option(argv[i], "--sclk", "--clk"))
        {
            number = &config->clk;
        }

        else if (option(argv[i], "--cs", NULL))
        {
            number = &config->cs;
        }

        else if (option(argv[i], "--baud", NULL))
        {
            number = &config->baud;
            config->baud_set = true;
        }

        else if (option(argv[i], "--rate", "--sample-rate"))
        {
            number = &config->rate;
        }

        else if (option(argv[i], "--publish", "--publish-rate"))
        {
            number = &config->publish_rate;
        }

        else if (option(argv[i], "--channels", "--mask"))
        {
            if (i + 1 >= argc || !parse_mask(argv[i + 1], &config->mask))
            {
                return false;
            }

            i++;
            continue;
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

        else
        {
            return false;
        }

        if (i + 1 >= argc || !process_parse_int(argv[i + 1], number))
        {
            return false;
        }

        i++;
    }

    if (config->bus > 1 || !spi_pin_valid(config->bus, config->mosi, 3) ||
        !spi_pin_valid(config->bus, config->miso, 0) || !spi_pin_valid(config->bus, config->clk, 2) ||
        config->cs >= NUM_BANK0_GPIOS || config->cs == config->mosi || config->cs == config->miso || config->cs == config->clk ||
        config->baud < 10000 || config->baud > 3600000 || !config->rate || config->rate > MCP_MAX_RATE ||
        !config->publish_rate || config->publish_rate > 1000 ||
        !config->key || !*config->key || strlen(config->key) + sizeof ":mask" > SHARED_KEY_SIZE)
    {
        return false;
    }

    for (const char *p = config->key; *p; p++)
    {
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e)
        {
            return false;
        }
    }

    return true;
}

static bool publish(const struct mcp_config *config, const char *suffix, enum shared_type type, const void *value, size_t length, bool register_only)
{
    char key[SHARED_KEY_SIZE];
    snprintf(key, sizeof key, "%s:%s", config->key, suffix);
    if (register_only)
    {
        return shared_register_result(key, type, 0) == SHARED_OK;
    }

    return shared_publish_result(key, value, length) == SHARED_OK;
}

static bool register_values(const struct mcp_config *config)
{
    static const char *const channels[] = {"ch0", "ch1", "ch2", "ch3", "ch4", "ch5", "ch6", "ch7"};
    if (!publish(config, "mask", SHARED_TYPE_U8, NULL, 0, true) ||
        !publish(config, "rate", SHARED_TYPE_U32, NULL, 0, true) ||
        !publish(config, "publish", SHARED_TYPE_U16, NULL, 0, true) ||
        !publish(config, "actual", SHARED_TYPE_U32, NULL, 0, true) ||
        !publish(config, "ring", SHARED_TYPE_U32, NULL, 0, true))
    {
        return false;
    }

    for (unsigned channel = 0; channel < MCP_CHANNELS; channel++)
    {
        if ((config->mask & (1u << channel)) && !publish(config, channels[channel], SHARED_TYPE_U16, NULL, 0, true))
        {
            return false;
        }
    }

    return true;
}

static bool read_channel(const struct mcp_config *config, unsigned channel, uint16_t *value)
{
    uint16_t tx[] = {(uint16_t)(0xc0 | (channel << 3)), 0};
    uint16_t rx[2] = {0};
    gpio_put(config->cs, 0);
    int length = spi_write16_read16_blocking(config->spi, tx, rx, 2);
    gpio_put(config->cs, 1);
    if (length != 2)
    {
        if (config->ring)
        {
            mcp3008_ring_push(config->ring, channel, 0, MCP3008_SAMPLE_ERROR);
        }

        return false;
    }

    *value = ((rx[0] & 1u) << 9) | (rx[1] & 0x1ffu);
    if (config->ring)
    {
        mcp3008_ring_push(config->ring, channel, *value, 0);
    }

#ifdef PICO_ON_DEVICE
    uint32_t cycles = ((uint64_t)kernel_clock_hz() * 270 + 999999999) / 1000000000;
    if (cycles)
    {
        busy_wait_at_least_cycles(cycles);
    }
#endif
    return true;
}

static unsigned selected_channels(uint32_t mask)
{
    unsigned count = 0;
    for (unsigned channel = 0; channel < MCP_CHANNELS; channel++)
    {
        count += (mask >> channel) & 1u;
    }

    return count;
}

static bool scan(const struct mcp_config *config, bool *failed, uint16_t values[8], bool valid[8], unsigned *conversions)
{
    bool current_failure = false;
    for (unsigned channel = 0; channel < MCP_CHANNELS; channel++)
    {
        if (!(config->mask & (1u << channel)))
        {
            continue;
        }

        if (!read_channel(config, channel, &values[channel]))
        {
            current_failure = true;
            continue;
        }

        valid[channel] = true;
        (*conversions)++;
    }

    if (current_failure && !*failed)
    {
        process_message(SEVERITY_WARNING, "[%s] one or more SPI conversions failed", config->key);
    }

    *failed = current_failure;
    return true;
}

static bool publish_actual(const struct mcp_config *config, uint32_t conversions, uint32_t elapsed)
{
    uint32_t actual = elapsed ? (uint32_t)((uint64_t)conversions * 1000 / elapsed) : 0;
    return publish(config, "actual", SHARED_TYPE_U32, &actual, sizeof actual, false);
}

static bool publish_values(const struct mcp_config *config, const uint16_t values[8], const bool valid[8])
{
    static const char *const channels[] = {"ch0", "ch1", "ch2", "ch3", "ch4", "ch5", "ch6", "ch7"};
    for (unsigned channel = 0; channel < MCP_CHANNELS; channel++)
    {
        if (valid[channel] && !publish(config, channels[channel], SHARED_TYPE_U16, &values[channel], sizeof values[channel], false))
        {
            process_message(SEVERITY_ERROR, "[%s] publication failed for %s", config->key, channels[channel]);
            return false;
        }
    }

    return true;
}

static void pace(uint32_t rate, uint32_t *start, uint32_t *scans)
{
    uint32_t now = kernel_ticks();
    if (!*scans)
    {
        *start = now;
    }

    (*scans)++;
    uint32_t elapsed = now - *start;
    uint32_t target = (uint32_t)((uint64_t)*scans * 1000 / rate);
    if (target > elapsed)
    {
        process_sleep(target - elapsed);
    }

    if (elapsed >= 1000)
    {
        *start = now;
        *scans = 0;
    }
}

static int main(int argc, char **argv)
{
    struct mcp_config config = {
        .bus = 0, .mosi = MCP_PIN_NONE, .miso = MCP_PIN_NONE, .clk = MCP_PIN_NONE, .cs = MCP_PIN_NONE,
        .baud = MCP_DEFAULT_BAUD, .mask = 0xff, .rate = MCP_DEFAULT_RATE, .publish_rate = 10, .key = "mcp3008",
    };
    if (!parse(argc, argv, &config))
    {
        process_print(app_mcp3008.usage);
        return EXIT_FAILURE;
    }

    if (!config.baud_set)
    {
        uint64_t requested = (uint64_t)config.rate * selected_channels(config.mask) * 18;
        if (requested > config.baud)
        {
            config.baud = requested > 3600000 ? 3600000 : (uint32_t)requested;
        }
    }

    if (!register_values(&config))
    {
        process_message(SEVERITY_ERROR, "[%s] shared registration failed", config.key);
        return EXIT_FAILURE;
    }

    if (!kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    uint32_t actual = kernel_spi_init(config.bus, config.baud);
    kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
    if (!actual)
    {
        process_message(SEVERITY_ERROR, "[%s] SPI%lu initialization failed", config.key, (unsigned long)config.bus);
        return EXIT_FAILURE;
    }

    config.spi = config.bus == 0 ? spi0 : spi1;
    kernel_gpio_set_function(config.mosi, GPIO_FUNC_SPI);
    kernel_gpio_set_function(config.miso, GPIO_FUNC_SPI);
    kernel_gpio_set_function(config.clk, GPIO_FUNC_SPI);
    kernel_gpio_init(config.cs);
    gpio_set_dir(config.cs, GPIO_OUT);
    gpio_put(config.cs, 1);

    uint8_t mask = config.mask;
    uint32_t rate = config.rate;
    uint16_t publish_rate = config.publish_rate;
    config.ring = mcp3008_ring_claim(config.key, config.mask, config.rate);
    if (!config.ring)
    {
        process_message(SEVERITY_WARNING, "[%s] sample ring unavailable", config.key);
    }

    uint32_t ring_capacity = config.ring ? config.ring->capacity : 0;
    if (!publish(&config, "mask", SHARED_TYPE_U8, &mask, sizeof mask, false) ||
        !publish(&config, "rate", SHARED_TYPE_U32, &rate, sizeof rate, false) ||
        !publish(&config, "publish", SHARED_TYPE_U16, &publish_rate, sizeof publish_rate, false) ||
        !publish(&config, "ring", SHARED_TYPE_U32, &ring_capacity, sizeof ring_capacity, false))
    {
        process_message(SEVERITY_ERROR, "[%s] metadata publication failed", config.key);
        if (config.ring)
        {
            mcp3008_ring_release(config.ring);
        }

        return EXIT_FAILURE;
    }

    uint32_t aggregate = config.rate * selected_channels(config.mask);
    if (aggregate > MCP_MAX_RATE || (uint64_t)aggregate * 18 > actual)
    {
        process_message(SEVERITY_WARNING, "[%s] requested aggregate %lu/s exceeds SPI/device limit (about %lu/s)",
                        config.key, (unsigned long)aggregate, (unsigned long)(actual / 18 < MCP_MAX_RATE ? actual / 18 : MCP_MAX_RATE));
    }

    process_message(SEVERITY_NORMAL, "[%s] SPI%lu mask=0x%02x rate=%lu Hz baud=%lu",
                    config.key, (unsigned long)config.bus, (unsigned)config.mask, (unsigned long)config.rate, (unsigned long)actual);
    uint32_t start = 0, scans = 0;
    uint32_t window = kernel_ticks(), window_conversions = 0, last_publish = window;
    unsigned conversions = 0;
    uint16_t values[MCP_CHANNELS] = {0};
    bool valid[MCP_CHANNELS] = {false};
    bool failed = false;
    bool first_publish = true;
    while (!process_cancelled())
    {
        if (!kernel_bus_lock(KERNEL_BUS_SPI, config.bus))
        {
            if (config.ring)
            {
                mcp3008_ring_release(config.ring);
            }

            return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
        }

        spi_set_format(config.spi, 9, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
        if (config.rate <= 1000)
        {
            scan(&config, &failed, values, valid, &conversions);
        }

        else
        {
            unsigned selected = selected_channels(config.mask);
            uint32_t transfer_us = (uint64_t)selected * 18 * 1000000 / actual;
            uint32_t interval_us = 1000000 / config.rate;
            uint32_t delay = interval_us > transfer_us ? interval_us - transfer_us : 0;
            for (unsigned burst = 0; burst + selected <= MCP_BURST_CONVERSIONS; burst += selected)
            {
                scan(&config, &failed, values, valid, &conversions);
                if (delay)
                {
                    wait_us(delay);
                }
            }
        }

        kernel_bus_unlock(KERNEL_BUS_SPI, config.bus);
        window_conversions += conversions;
        uint32_t now = kernel_ticks();
        uint32_t elapsed = now - window;
        if (first_publish || now - last_publish >= 1000 / config.publish_rate || elapsed >= 1000)
        {
            if (!publish_values(&config, values, valid) ||
                !publish_actual(&config, window_conversions, elapsed))
            {
                if (config.ring)
                {
                    mcp3008_ring_release(config.ring);
                }

                return EXIT_FAILURE;
            }

            last_publish = now;
            first_publish = false;
        }

        if (elapsed >= 1000)
        {
            window = now;
            window_conversions = 0;
        }

        conversions = 0;
        if (config.rate <= 1000)
        {
            pace(config.rate, &start, &scans);
        }

        else
        {
            thread_yield();
        }
    }

    if (config.ring)
    {
        mcp3008_ring_release(config.ring);
    }

    return EXIT_SUCCESS;
}

const struct process app_mcp3008 = {
    .name = "mcp3008",
    .help = "Read MCP3008 10-bit ADC channels",
    .usage = "usage: mcp3008\n"
             "    --mosi <pin> (alias --din)\n"
             "    --miso <pin> (alias --dout)\n"
             "    --sclk <pin> (alias --clk)\n"
             "    --cs <pin>\n"
             "    [--spi <0|1> (default 0)]\n"
             "    [--baud <10000-3600000> (default 1000000)]\n"
             "    [--channels <mask> (alias --mask; decimal/0x/0b; default 0xff)]\n"
             "    [--rate <1-200000 Hz> (alias --sample-rate; default 10)]\n"
             "    [--publish <1-1000 Hz> (alias --publish-rate; default 10)]\n"
             "    [--key <prefix> (default mcp3008)]\n",
    .entry = main,
};
