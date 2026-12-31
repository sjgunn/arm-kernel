#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main mcp3008_main
#include "../src/apps/drivers/mcp3008.c"
#undef main

static struct spi_inst
{
    unsigned bus;
} buses[2] = {{0}, {1}};
spi_inst_t *spi0 = &buses[0];
spi_inst_t *spi1 = &buses[1];

static bool stopped, bus_locked, cs = true, fail_channel;
static unsigned scans, reads, registrations, publications, sleeps, formats, yields;
static uint32_t now, baud, mask, rate, last_sleep;
static uint16_t values[8];
static bool registered[8], published[8];
static const char *expected_key = "mcp3008";
static char output[1024];
static uint8_t public_memory[2048] __attribute__((aligned(32)));
static struct mcp3008_ring *ring;

void *kernel_shared_memory(size_t *size)
{
    if (size)
    {
        *size = sizeof public_memory;
    }

    return public_memory;
}

uint32_t process_current_id(void)
{
    return 42;
}

bool process_exists(uint32_t id)
{
    return id == 42;
}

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

bool kernel_bus_lock(enum kernel_bus bus, unsigned index)
{
    assert(bus == KERNEL_BUS_SPI && index == 0 && !bus_locked);
    bus_locked = true;
    return true;
}

bool kernel_bus_unlock(enum kernel_bus bus, unsigned index)
{
    assert(bus == KERNEL_BUS_SPI && index == 0 && bus_locked);
    bus_locked = false;
    return true;
}

uint32_t kernel_spi_init(unsigned bus, uint32_t baudrate)
{
    assert(bus == 0 && bus_locked);
    baud = baudrate;
    return baudrate;
}

void gpio_set_function(unsigned pin, unsigned function)
{
    assert((pin == 19 || pin == 16 || pin == 18) && function == GPIO_FUNC_SPI);
}

bool kernel_gpio_set_function(unsigned pin, unsigned function)
{
    gpio_set_function(pin, function);
    return true;
}

void gpio_init(unsigned pin)
{
    assert(pin == 17);
}

bool kernel_gpio_init(unsigned pin)
{
    gpio_init(pin);
    return true;
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert(pin == 17 && out);
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin == 17);
    cs = value;
}

void spi_set_format(spi_inst_t *spi, unsigned bits, unsigned cpol, unsigned cpha, unsigned order)
{
    assert(bus_locked && spi == spi0 && bits == 9 && cpol == SPI_CPOL_0 && cpha == SPI_CPHA_0 && order == SPI_MSB_FIRST);
    formats++;
}

int spi_write16_read16_blocking(spi_inst_t *spi, const uint16_t *tx, uint16_t *rx, size_t length)
{
    assert(bus_locked && spi == spi0 && !cs && length == 2 && tx[1] == 0);
    unsigned channel = (tx[0] >> 3) & 7;
    assert((tx[0] & 0x1c7) == 0xc0);
    reads++;
    if (fail_channel && channel == 3)
    {
        return 0;
    }

    uint16_t value = 0x123 + channel;
    rx[0] = (value >> 9) & 1;
    rx[1] = value & 0x1ff;
    return (int)length;
}

static bool suffix(const char *key, const char *name)
{
    char expected[SHARED_KEY_SIZE];
    snprintf(expected, sizeof expected, "%s:%s", expected_key, name);
    return strcmp(key, expected) == 0;
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    assert(!max_len);
    if (suffix(key, "mask"))
    {
        assert(type == SHARED_TYPE_U8);
    }

    else if (suffix(key, "rate"))
    {
        assert(type == SHARED_TYPE_U32);
    }

    else if (suffix(key, "publish"))
    {
        assert(type == SHARED_TYPE_U16);
    }

    else if (suffix(key, "actual"))
    {
        assert(type == SHARED_TYPE_U32);
    }

    else if (suffix(key, "ring"))
    {
        assert(type == SHARED_TYPE_U32);
    }

    else
    {
        assert(type == SHARED_TYPE_U16);
        for (unsigned i = 0; i < 8; i++)
        {
            char name[4];
            snprintf(name, sizeof name, "ch%u", i);
            if (suffix(key, name))
            {
                registered[i] = true;
                registrations++;
                return SHARED_OK;
            }
        }

        assert(0 && "unknown key");
    }

    registrations++;
    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    assert(!bus_locked);
    if (suffix(key, "mask"))
    {
        assert(len == sizeof(uint8_t));
        memcpy(&mask, value, len);
    }

    else if (suffix(key, "rate"))
    {
        assert(len == sizeof(uint32_t));
        memcpy(&rate, value, len);
    }

    else if (suffix(key, "publish") || suffix(key, "actual") || suffix(key, "ring"))
    {
        assert(len == (suffix(key, "publish") ? sizeof(uint16_t) : sizeof(uint32_t)));
    }

    else
    {
        for (unsigned i = 0; i < 8; i++)
        {
            char name[4];
            snprintf(name, sizeof name, "ch%u", i);
            if (suffix(key, name))
            {
                assert(len == sizeof values[i]);
                memcpy(&values[i], value, len);
                published[i] = true;
                publications++;
                return SHARED_OK;
            }
        }

        assert(0 && "unknown key");
    }

    publications++;
    return SHARED_OK;
}

uint32_t kernel_ticks(void)
{
    return now;
}

void process_sleep(uint32_t ms)
{
    last_sleep = ms;
    now += ms;
    sleeps++;
    if (++scans >= 3)
    {
        stopped = true;
    }
}

void thread_yield(void)
{
    yields++;
    now++;
    if (yields >= 3)
    {
        stopped = true;
    }
}

bool process_cancelled(void)
{
    return stopped;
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
    stopped = bus_locked = fail_channel = false;
    cs = true;
    scans = reads = registrations = publications = sleeps = formats = yields = 0;
    now = baud = mask = rate = last_sleep = 0;
    memset(values, 0, sizeof values);
    memset(registered, 0, sizeof registered);
    memset(published, 0, sizeof published);
    expected_key = "mcp3008";
    memset(public_memory, 0, sizeof public_memory);
    ring = mcp3008_ring_memory();
    output[0] = '\0';
}

int main(void)
{
    reset();
    char *invalid[] = {"mcp3008", "--mosi", "19"};
    assert(mcp3008_main(3, invalid) == EXIT_FAILURE && strstr(output, "usage:"));

    char *selected[] = {"mcp3008", "--spi", "0", "--mosi", "19", "--miso", "16", "--sclk", "18",
                        "--cs", "17", "--channels", "0x05", "--rate", "20"};
    reset();
    assert(mcp3008_main(sizeof selected / sizeof selected[0], selected) == EXIT_SUCCESS);
    assert(baud == 1000000 && mask == 5 && rate == 20 && last_sleep == 50 && sleeps == 3);
    assert(registrations == 7 && registered[0] && registered[2] && !registered[1]);
    assert(published[0] && published[2] && values[0] == 0x123 && values[2] == 0x125);
    assert(reads == 6 && formats == 3 && cs && !bus_locked);
    struct mcp3008_sample samples[8];
    uint32_t cursor = 0, dropped = 0;
    assert(mcp3008_ring_read(ring, &cursor, samples, 8, &dropped) == 6 && !dropped);
    assert(samples[0].channel == 0 && samples[0].value == 0x123 && samples[1].channel == 2 && samples[1].value == 0x125);

    char *binary[] = {"mcp3008", "--din", "19", "--dout", "16", "--clk", "18", "--cs", "17",
                       "--mask", "0b00001001", "--sample-rate", "100", "--key", "adc"};
    reset();
    expected_key = "adc";
    assert(mcp3008_main(sizeof binary / sizeof binary[0], binary) == EXIT_SUCCESS);
    assert(mask == 9 && rate == 100 && registered[0] && registered[3] && !registered[2]);
    assert(last_sleep == 10 && values[3] == 0x126);

    char *failure[] = {"mcp3008", "--mosi", "19", "--miso", "16", "--sclk", "18", "--cs", "17",
                        "--mask", "0x08"};
    reset();
    fail_channel = true;
    assert(mcp3008_main(sizeof failure / sizeof failure[0], failure) == EXIT_SUCCESS);
    assert(!published[3] && strstr(output, "conversions failed") && cs && !bus_locked);
    assert(ring->sequence == 3 && ring->errors == 3);
    cursor = 0;
    assert(mcp3008_ring_read(ring, &cursor, samples, 1, &dropped) == 1 && samples[0].flags == MCP3008_SAMPLE_ERROR);

    char *bad_mask[] = {"mcp3008", "--mosi", "19", "--miso", "16", "--sclk", "18", "--cs", "17",
                        "--mask", "0x100"};
    reset();
    assert(mcp3008_main(sizeof bad_mask / sizeof bad_mask[0], bad_mask) == EXIT_FAILURE);

    char *bad_rate[] = {"mcp3008", "--mosi", "19", "--miso", "16", "--sclk", "18", "--cs", "17",
                        "--rate", "200001"};
    reset();
    assert(mcp3008_main(sizeof bad_rate / sizeof bad_rate[0], bad_rate) == EXIT_FAILURE);

    char *defaults[] = {"mcp3008", "--mosi", "19", "--miso", "16", "--sclk", "18", "--cs", "17"};
    reset();
    assert(mcp3008_main(sizeof defaults / sizeof defaults[0], defaults) == EXIT_SUCCESS);
    assert(mask == 0xff && rate == 10 && registrations == 13 && reads == 24 && last_sleep == 100);

    char *fast[] = {"mcp3008", "--mosi", "19", "--miso", "16", "--sclk", "18", "--cs", "17",
                    "--mask", "1", "--rate", "200000", "--publish", "1000"};
    reset();
    assert(mcp3008_main(sizeof fast / sizeof fast[0], fast) == EXIT_SUCCESS);
    assert(baud == 3600000 && rate == 200000 && reads == 384 && yields == 3 && sleeps == 0);
    assert(ring->sequence == 384);

    reset();
    mcp3008_ring_claim("mcp3008", 1, 200000);
    for (unsigned i = 0; i < MCP3008_RING_CAPACITY + 8; i++)
    {
        assert(mcp3008_ring_push(ring, 0, i & 0x3ff, 0));
    }

    cursor = 0;
    dropped = 0;
    assert(mcp3008_ring_read(ring, &cursor, samples, 8, &dropped) == 8 && dropped == 8);
    assert(cursor == 16 && samples[0].value == 8);

    ring->owner = 99;
    strcpy(ring->name, "mcp3008");
    assert(!mcp3008_ring_lookup("mcp3008"));
    assert(mcp3008_ring_claim("mcp3008", 1, 200000) == ring && ring->sequence == 0 && ring->active);
    puts("mcp3008 tests passed");
}
