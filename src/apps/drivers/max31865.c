/**
 * test: max31865 --spi 0 --mosi 7 --miso 4 --sclk 6 --cs 9 --baud 1000000 --key Fuel
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "../../process.h"

#define REGISTER_CONFIG 0x00
#define REGISTER_RTD_MSB 0x01
#define REGISTER_FAULT_STATUS 0x07
#define WRITE_MASK 0x80
#define CONFIG_VBIAS 0x80
#define CONFIG_ONE_SHOT 0x20
#define CONFIG_THREE_WIRE 0x10
#define CONFIG_FAULT_CLEAR 0x02
#define CONFIG_FILTER_50HZ 0x01
#define RTD_FAULT 0x01
#define BIAS_SETTLE_MS 10
#define CONVERSION_MS 80
#define CALLENDAR_A 3.9083e-3f
#define CALLENDAR_B -5.775e-7f
#define CALLENDAR_C -4.183e-12f

const struct process app_max31865;

typedef enum
{
    WIREMODE_TWO_OR_FOUR_WIRE,
    WIREMODE_THREE_WIRE,
} WIREMODE;

typedef enum
{
    FILTERMODE_60HZ,
    FILTERMODE_50HZ,
} FILTERMODE;

struct max31865_config
{
    spi_inst_t *spi;
    uint32_t cs_pin;
    WIREMODE wire_mode;
    FILTERMODE filter_mode;
    float reference_resistor;
    float nominal_resistor;
};

static bool spi_pin_valid(uint32_t bus, uint32_t pin, uint32_t role)
{
    return pin < NUM_BANK0_GPIOS && ((pin / 8) & 1u) == bus && (pin % 4) == role;
}

static bool parse_resistance(const char *text, float *value)
{
    if (!text || !*text)
    {
        return false;
    }

    float whole = 0.0f;
    float fraction = 0.0f;
    float scale = 0.1f;
    bool decimal = false;
    bool digits = false;
    for (; *text; text++)
    {
        if (*text == '.' && !decimal)
        {
            decimal = true;
            continue;
        }

        if (*text < '0' || *text > '9')
        {
            return false;
        }

        digits = true;
        unsigned digit = (unsigned)(*text - '0');
        if (decimal)
        {
            if (scale < 0.000001f)
            {
                return false;
            }

            fraction += digit * scale;
            scale *= 0.1f;
        }

        else
        {
            if (whole > 10000.0f / 10.0f)
            {
                return false;
            }

            whole = whole * 10.0f + digit;
        }
    }

    float parsed = whole + fraction;
    if (!digits || parsed <= 0.0f || parsed > 10000.0f)
    {
        return false;
    }

    *value = parsed;
    return true;
}

static uint8_t read_register(struct max31865_config *config, uint8_t register_address)
{
    spi_set_format(config->spi, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);

    const uint8_t tx[2] = {(register_address & 0x7F), 0xFF};
    uint8_t rx[2] = {0, 0};

    gpio_put(config->cs_pin, 0);
    spi_write_read_blocking(config->spi, tx, rx, 2);
    gpio_put(config->cs_pin, 1);

    return rx[1];
}

static void read_registers(struct max31865_config *config, uint8_t start_register, uint8_t *buffer, size_t len)
{
    if (len == 0)
    {
        return;
    }

    spi_set_format(config->spi, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);

    const uint8_t reg = (start_register & 0x7F);
    gpio_put(config->cs_pin, 0);
    spi_write_blocking(config->spi, &reg, 1);
    for (size_t i = 0; i < len; ++i)
    {
        uint8_t tx = 0xFF;
        uint8_t rx = 0;
        spi_write_read_blocking(config->spi, &tx, &rx, 1);
        buffer[i] = rx;
    }

    gpio_put(config->cs_pin, 1);
}

static void write_register(struct max31865_config *config, uint8_t reg, uint8_t value)
{
    spi_set_format(config->spi, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);

    const uint8_t tx[2] = {((reg & 0x7F) | WRITE_MASK), value};

    gpio_put(config->cs_pin, 0);
    spi_write_blocking(config->spi, tx, 2);
    gpio_put(config->cs_pin, 1);
}

static float resistance_to_temperature(const float nominal, float resistance)
{
    if (nominal <= 0.0f || resistance < 0.0f)
    {
        return NAN;
    }

    const float z1 = -CALLENDAR_A;
    const float z2 = CALLENDAR_A * CALLENDAR_A - (4.0f * CALLENDAR_B);
    const float z3 = (4.0f * CALLENDAR_B) / nominal;
    const float z4 = 2.0f * CALLENDAR_B;
    const float discriminant = z2 + (z3 * resistance);

    if (discriminant >= 0.0f)
    {
        const float temperature = (sqrtf(discriminant) + z1) / z4;
        if (temperature >= 0.0f)
        {
            return temperature;
        }
    }

    // The inverse Callendar-Van Dusen polynomial is used below 0 C.
    float r = (resistance / nominal) * 100.0f;
    float temperature = -242.02f;
    temperature += 2.2228f * r;
    r *= (resistance / nominal) * 100.0f;
    temperature += 2.5859e-3f * r;
    r *= (resistance / nominal) * 100.0f;
    temperature -= 4.8260e-6f * r;
    r *= (resistance / nominal) * 100.0f;
    temperature -= 2.8183e-8f * r;
    r *= (resistance / nominal) * 100.0f;
    temperature += 1.5243e-10f * r;

    return temperature;
}

/**
 * @brief Read and publish MAX31865 RTD conversions.
 * @param argc Argument count.
 * @param argv Named SPI bus, pins, shared key, and optional baud rate.
 * @returns EXIT_SUCCESS on cancellation, EXIT_FAILURE on invalid input or startup failure.
 */
static int main(int argc, char **argv)
{
    uint32_t spi = 99;
    uint32_t mosi_pin = 99;
    uint32_t miso_pin = 99;
    uint32_t sclk_pin = 99;
    uint32_t cs_pin = 99;
    FILTERMODE filter = FILTERMODE_50HZ;
    WIREMODE wire = WIREMODE_THREE_WIRE;
    float reference = 430.0f;
    float nominal = 100.0f;
    uint32_t baudrate = 1000000;
    bool invalid = false;
    bool invalid_baud = false;
    const char *key = NULL;

    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--spi") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &spi);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--cs") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &cs_pin);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--mosi") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &mosi_pin);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--miso") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &miso_pin);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--sclk") == 0 && i + 1 < argc)
        {
            process_parse_int(argv[i + 1], &sclk_pin);
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc)
        {
            key = argv[i + 1];
            i++;
            continue;
        }

        else if (strcmp(argv[i], "--baud") == 0)
        {
            if (i + 1 >= argc || !process_parse_int(argv[i + 1], &baudrate))
            {
                invalid_baud = true;
            }

            else
            {
                i++;
            }

            continue;
        }

        else if (strcmp(argv[i], "--filter") == 0)
        {
            uint32_t value;
            if (i + 1 >= argc || !process_parse_int(argv[i + 1], &value) || (value != 50 && value != 60))
            {
                invalid = true;
            }

            else
            {
                filter = value == 50 ? FILTERMODE_50HZ : FILTERMODE_60HZ;
                i++;
            }

            continue;
        }

        else if (strcmp(argv[i], "--wire") == 0)
        {
            uint32_t value;
            if (i + 1 >= argc || !process_parse_int(argv[i + 1], &value) || (value != 3 && value != 4))
            {
                invalid = true;
            }

            else
            {
                wire = value == 3 ? WIREMODE_THREE_WIRE : WIREMODE_TWO_OR_FOUR_WIRE;
                i++;
            }

            continue;
        }

        else if (strcmp(argv[i], "--reference") == 0)
        {
            if (i + 1 >= argc || !parse_resistance(argv[i + 1], &reference))
            {
                invalid = true;
            }

            else
            {
                i++;
            }

            continue;
        }

        else if (strcmp(argv[i], "--nominal") == 0)
        {
            if (i + 1 >= argc || !parse_resistance(argv[i + 1], &nominal))
            {
                invalid = true;
            }

            else
            {
                i++;
            }

            continue;
        }

        else if (strncmp(argv[i], "--", 2) == 0)
        {
            invalid = true;
        }
    }

    if (invalid_baud || !baudrate)
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid SPI baud rate");
        return EXIT_FAILURE;
    }

    if (invalid)
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid option value");
        return EXIT_FAILURE;
    }

    if (spi != 0 && spi != 1)
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid or missing SPI bus");
        return EXIT_FAILURE;
    }

    if (!spi_pin_valid(spi, mosi_pin, 3))
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid TX/MOSI pin for SPI%lu", (unsigned long)spi);
        return EXIT_FAILURE;
    }

    if (!spi_pin_valid(spi, miso_pin, 0))
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid RX/MISO pin for SPI%lu", (unsigned long)spi);
        return EXIT_FAILURE;
    }

    if (!spi_pin_valid(spi, sclk_pin, 2))
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid SCLK pin for SPI%lu", (unsigned long)spi);
        return EXIT_FAILURE;
    }

    if (cs_pin >= NUM_BANK0_GPIOS || cs_pin == mosi_pin || cs_pin == miso_pin || cs_pin == sclk_pin)
    {
        process_message(SEVERITY_WARNING, "MAX31865: Invalid or missing CS pin");
        return EXIT_FAILURE;
    }

    if (!key || !*key)
    {
        process_message(SEVERITY_WARNING, "MAX31865: Missing shared key");
        return EXIT_FAILURE;
    }

    size_t key_length = strlen(key);

    char rtd_key[key_length + 6];
    snprintf(rtd_key, sizeof(rtd_key), "%s:rtd", key);

    char fault_key[key_length + 8];
    snprintf(fault_key, sizeof(fault_key), "%s:fault", key);

    char resistance_key[key_length + 13];
    snprintf(resistance_key, sizeof(resistance_key), "%s:resistance", key);

    if (shared_register_result(key, SHARED_TYPE_F32, 0) != SHARED_OK ||
        shared_register_result(rtd_key, SHARED_TYPE_U16, 0) != SHARED_OK ||
        shared_register_result(fault_key, SHARED_TYPE_U16, 0) != SHARED_OK ||
        shared_register_result(resistance_key, SHARED_TYPE_F32, 0) != SHARED_OK)
    {
        process_message(SEVERITY_CRITICAL, "MAX31865: [%s] Shared key registration failed", key);
        return EXIT_FAILURE;
    }

    uint32_t actual_baudrate = kernel_spi_init(spi, baudrate);
    if (!actual_baudrate)
    {
        process_message(SEVERITY_WARNING, "MAX31865: [%s] SPI baud rate unavailable", key);
        return EXIT_FAILURE;
    }

    gpio_set_function(mosi_pin, GPIO_FUNC_SPI);
    gpio_set_function(miso_pin, GPIO_FUNC_SPI);
    gpio_set_function(sclk_pin, GPIO_FUNC_SPI);
    gpio_init(cs_pin);
    gpio_set_dir(cs_pin, GPIO_OUT);
    gpio_put(cs_pin, 1);

    process_message(SEVERITY_NORMAL, "MAX31865: [%s] MOSI pin = %lu, MISO pin = %lu, SCLK pin = %lu, CS pin = %lu, Baud = %lu",
                    key, (unsigned long)mosi_pin, (unsigned long)miso_pin, (unsigned long)sclk_pin, (unsigned long)cs_pin, (unsigned long)actual_baudrate);

    struct max31865_config sensor;
    sensor.spi = spi == 0 ? spi0 : spi1;
    sensor.cs_pin = cs_pin;
    sensor.wire_mode = wire;
    sensor.filter_mode = filter;
    sensor.reference_resistor = reference;
    sensor.nominal_resistor = nominal;

    uint32_t config = CONFIG_VBIAS;
    if (sensor.wire_mode == WIREMODE_THREE_WIRE)
    {
        config |= CONFIG_THREE_WIRE;
    }

    if (sensor.filter_mode == FILTERMODE_50HZ)
    {
        config |= CONFIG_FILTER_50HZ;
    }

    write_register(&sensor, REGISTER_CONFIG, config | CONFIG_FAULT_CLEAR);
    process_sleep(BIAS_SETTLE_MS);

    bool fault_reported = false;
    while (!process_cancelled())
    {
        write_register(&sensor, REGISTER_CONFIG, config | CONFIG_ONE_SHOT);

        process_sleep(CONVERSION_MS);
        if (process_cancelled())
        {
            break;
        }

        uint8_t rtd_bytes[2] = {0, 0};
        read_registers(&sensor, REGISTER_RTD_MSB, rtd_bytes, 2);
        const uint16_t raw = (uint16_t)(((uint16_t)(rtd_bytes[0]) << 8) | rtd_bytes[1]);

        const uint16_t rtd = (uint16_t)(raw >> 1);
        const uint16_t fault = read_register(&sensor, REGISTER_FAULT_STATUS);
        bool faulted = (raw & RTD_FAULT) || fault;
        const float resistance = faulted ? NAN : (float)rtd * sensor.reference_resistor / 32768.0f;
        const float temperature = faulted ? NAN : resistance_to_temperature(sensor.nominal_resistor, resistance);
        if (faulted && !fault_reported)
        {
            process_message(SEVERITY_WARNING, "MAX31865: [%s] RTD fault: status=0x%02x, flag=%u", key, (unsigned)fault, (unsigned)(raw & RTD_FAULT));
        }

        fault_reported = faulted;

        bool published = true;
        if (shared_publish_result(key, &temperature, sizeof temperature) != SHARED_OK)
        {
            process_message(SEVERITY_CRITICAL, "MAX31865: [%s] Failed to publish result", key);
            published = false;
        }

        if (shared_publish_result(rtd_key, &rtd, sizeof rtd) != SHARED_OK)
        {
            process_message(SEVERITY_CRITICAL, "MAX31865: [%s] Failed to publish result for key %s", key, rtd_key);
            published = false;
        }

        if (shared_publish_result(fault_key, &fault, sizeof fault) != SHARED_OK)
        {
            process_message(SEVERITY_CRITICAL, "MAX31865: [%s] Failed to publish result for key %s", key, fault_key);
            published = false;
        }

        if (shared_publish_result(resistance_key, &resistance, sizeof resistance) != SHARED_OK)
        {
            process_message(SEVERITY_CRITICAL, "MAX31865: [%s] Failed to publish result for key %s", key, resistance_key);
            published = false;
        }

        if (published && !faulted)
        {
            process_printf("MAX31865: '%s' = %.2f, '%s' = %u, '%s' = %u, '%s' = %.2f\n", key, (double)temperature, rtd_key, rtd, fault_key, fault, resistance_key, (double)resistance);
        }
    }

    return EXIT_SUCCESS;
}

const struct process app_max31865 = {
    .name = "max31865",
    .help = "Reads a MAX31865 PT100/1000 RTD to digital converter",
    .usage = "usage: max31865\n"
             "    --spi <0|1>\n"
             "    --mosi <pin>\n"
             "    --miso <pin>\n"
             "    --sclk <pin>\n"
             "    --cs <pin>\n"
             "    --key <key>\n"
             "    [--baud <hz> (default 1000000)]\n"
             "    [--filter <50|60> (default 50)]\n"
             "    [--wire <3|4> (default 3)]\n"
             "    [--reference <ohms> (default 430)]\n"
             "    [--nominal <ohms> (default 100)]\n",
    .entry = main,
};
