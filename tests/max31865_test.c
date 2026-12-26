#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main max31865_main
#include "../src/apps/drivers/max31865.c"
#undef main

static struct spi_inst
{
    unsigned bus;
} buses[2] = {{0}, {1}};
spi_inst_t *spi0 = &buses[0];
spi_inst_t *spi1 = &buses[1];

static bool stopped, cs, reading_rtd, rtd_fault, bus_locked;
static unsigned formats, writes, reads, sleeps, publishes;
static uint32_t spi_baud;
static uint8_t expected_config, fault_status;
static float expected_reference;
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

void gpio_init(unsigned pin)
{
    assert(pin == 9);
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert(pin == 9 && out);
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin == 9);
    cs = value;
}

void gpio_set_function(unsigned pin, unsigned function)
{
    assert(function == GPIO_FUNC_SPI);
    assert(pin == 7 || pin == 4 || pin == 6);
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    (void)max_len;
    if (strcmp(key, "Fuel") == 0 || strcmp(key, "Fuel:resistance") == 0)
    {
        assert(type == SHARED_TYPE_F32);
    }

    else
    {
        assert((strcmp(key, "Fuel:rtd") == 0 || strcmp(key, "Fuel:fault") == 0) && type == SHARED_TYPE_U16);
    }

    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    publishes++;
    if (strcmp(key, "Fuel:rtd") == 0)
    {
        assert(len == sizeof(uint16_t) && *(const uint16_t *)value == 0x0c40);
    }

    else if (strcmp(key, "Fuel:fault") == 0)
    {
        assert(len == sizeof(uint16_t) && *(const uint16_t *)value == fault_status);
    }

    else if (strcmp(key, "Fuel:resistance") == 0)
    {
        assert(len == sizeof(float));
        if (fault_status || rtd_fault)
        {
            assert(isnan(*(const float *)value));
        }

        else
        {
            assert(fabsf(*(const float *)value - 3136.0f * expected_reference / 32768.0f) < 0.001f);
        }

        stopped = true;
    }

    else
    {
        assert(strcmp(key, "Fuel") == 0 && len == sizeof(float));
        if (fault_status || rtd_fault)
        {
            assert(isnan(*(const float *)value));
        }
    }

    return SHARED_OK;
}

void spi_set_format(spi_inst_t *spi, unsigned bits, unsigned cpol, unsigned cpha, unsigned order)
{
    assert(bus_locked && spi == spi0 && bits == 8 && cpol == SPI_CPOL_0 && cpha == SPI_CPHA_1 && order == SPI_MSB_FIRST);
    formats++;
}

uint32_t kernel_spi_init(unsigned bus, uint32_t baudrate)
{
    assert(bus_locked && bus == 0);
    spi_baud = baudrate;
    return baudrate == 1 ? 0 : baudrate;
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

int spi_write_read_blocking(spi_inst_t *spi, const uint8_t *src, uint8_t *dst, size_t len)
{
    assert(bus_locked && spi == spi0 && !cs);
    reads++;
    if (len == 1)
    {
        assert(reading_rtd && src[0] == 0xff);
        static unsigned index;
        uint8_t bytes[] = {0x18, (uint8_t)(0x80 | rtd_fault)};
        dst[0] = bytes[index++ % 2];
    }

    else
    {
        assert(reading_rtd && len == 2 && src[0] == 7 && src[1] == 0xff);
        dst[1] = fault_status;
    }

    return (int)len;
}

int spi_write_blocking(spi_inst_t *spi, const uint8_t *src, size_t len)
{
    assert(bus_locked && spi == spi0 && !cs);
    writes++;
    if (len == 2)
    {
        assert(src[0] == 0x80);
        assert(src[1] == (writes == 1 ? expected_config | CONFIG_FAULT_CLEAR : expected_config | CONFIG_ONE_SHOT));
    }

    else
    {
        assert(len == 1 && src[0] == 1);
        reading_rtd = true;
    }

    return (int)len;
}

bool process_cancelled(void)
{
    return stopped;
}

void process_sleep(uint32_t ms)
{
    assert(ms == (sleeps == 0 ? BIAS_SETTLE_MS : CONVERSION_MS));
    sleeps++;
}

void process_message(enum severity severity, const char *format, ...)
{
    (void)severity;
    size_t used = strlen(output);
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
}

void process_printf(const char *format, ...)
{
    size_t used = strlen(output);
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
}

static void reset(void)
{
    stopped = cs = reading_rtd = rtd_fault = bus_locked = false;
    formats = writes = reads = sleeps = publishes = 0;
    spi_baud = 0;
    expected_config = 0x91;
    fault_status = 0;
    expected_reference = 430.0f;
    output[0] = '\0';
}

int main(void)
{
    reset();
    char *args[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--cs", "9", "--key", "Fuel"};
    assert(app_max31865.entry(13, args) == EXIT_SUCCESS);
    assert(formats == 4 && writes == 3 && reads == 3 && sleeps == 2 && publishes == 4 && cs);
    assert(spi_baud == 1000000);
    assert(strstr(output, "Fuel"));
    reset();
    char *bad[] = {"max31865", "--spi", "0", "--mosi", "6", "--miso", "7", "--sclk", "8", "--cs", "9", "--key", "Fuel"};
    assert(app_max31865.entry(13, bad) == EXIT_FAILURE && strstr(output, "Invalid TX/MOSI"));
    assert(!formats);
    reset();
    char *bad_cs[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--key", "Fuel"};
    assert(app_max31865.entry(11, bad_cs) == EXIT_FAILURE && strstr(output, "Invalid or missing CS"));
    reset();
    char *custom_baud[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--cs", "9", "--key", "Fuel", "--baud", "2000000"};
    assert(app_max31865.entry(15, custom_baud) == EXIT_SUCCESS && spi_baud == 2000000);
    reset();
    char *bad_baud[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--cs", "9", "--key", "Fuel", "--baud", "bad"};
    assert(app_max31865.entry(15, bad_baud) == EXIT_FAILURE && strstr(output, "Invalid SPI baud"));
    reset();
    char *unavailable_baud[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--cs", "9", "--key", "Fuel", "--baud", "1"};
    assert(app_max31865.entry(15, unavailable_baud) == EXIT_FAILURE && strstr(output, "SPI baud rate unavailable"));
    reset();
    expected_config = 0x80;
    expected_reference = 400.0f;
    char *options[] = {"max31865", "--spi", "0", "--mosi", "7", "--miso", "4", "--sclk", "6", "--cs", "9", "--key", "Fuel", "--filter", "60", "--wire", "4", "--reference", "400.0", "--nominal", "1000"};
    assert(app_max31865.entry(21, options) == EXIT_SUCCESS);
    reset();
    fault_status = 4;
    assert(app_max31865.entry(13, args) == EXIT_SUCCESS && publishes == 4);
    assert(strstr(output, "RTD fault: status=0x04"));
    reset();
    rtd_fault = true;
    assert(app_max31865.entry(13, args) == EXIT_SUCCESS && publishes == 4);
    assert(strstr(output, "RTD fault: status=0x00, flag=1"));
    assert(fabsf(resistance_to_temperature(100.0f, 100.0f)) < 0.01f);
    assert(fabsf(resistance_to_temperature(100.0f, 138.505f) - 100.0f) < 0.02f);
    assert(fabsf(resistance_to_temperature(100.0f, 18.52f) + 200.0f) < 0.02f);
    assert(fabsf(resistance_to_temperature(1000.0f, 1385.05f) - 100.0f) < 0.02f);
    assert(isnan(resistance_to_temperature(0.0f, 100.0f)));
    assert(spi_pin_valid(1, 11, 3) && spi_pin_valid(1, 8, 0) && spi_pin_valid(1, 10, 2));
    puts("MAX31865 tests passed");
}
