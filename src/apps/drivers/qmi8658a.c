#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "../../process.h"

#define QMI_PIN_NONE 99
#define QMI_ADDRESS_AUTO 0
#define QMI_ADDRESS_LOW 0x6a
#define QMI_ADDRESS_HIGH 0x6b
#define QMI_WHO_AM_I 0x00
#define QMI_REVISION 0x01
#define QMI_CTRL1 0x02
#define QMI_CTRL2 0x03
#define QMI_CTRL3 0x04
#define QMI_CTRL5 0x06
#define QMI_CTRL7 0x08
#define QMI_STATUS0 0x2e
#define QMI_TEMP 0x33
#define QMI_ACCEL 0x35
#define QMI_GYRO 0x3b
#define QMI_CHIP_ID 0x05
#define QMI_DEFAULT_BAUD 400000
#define QMI_DEFAULT_POLL 100

const struct process app_qmi8658a;

struct qmi_config
{
    i2c_inst_t i2c;
    uint32_t bus;
    uint32_t sda;
    uint32_t scl;
    uint32_t irq;
    uint32_t address;
    uint32_t baud;
    uint32_t poll;
    uint32_t accel;
    uint32_t gyro;
    uint32_t odr;
    bool lpf;
    const char *key;
    int last_write;
    int last_read;
    uint8_t revision;
};

static bool option(const char *text, const char *name, const char *alias)
{
    return strcmp(text, name) == 0 || (alias && strcmp(text, alias) == 0);
}

static bool pin_valid(uint32_t bus, uint32_t pin, bool scl)
{
    return pin < NUM_BANK0_GPIOS && ((pin / 2) & 1u) == bus && (pin & 1u) == scl;
}

static bool parse_address(const char *text, uint32_t *address)
{
    if (!text || !*text)
    {
        return false;
    }

    if (option(text, "auto", NULL))
    {
        *address = QMI_ADDRESS_AUTO;
        return true;
    }

    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        uint32_t value = 0;
        for (const char *p = text + 2; *p; p++)
        {
            unsigned digit;
            if (*p >= '0' && *p <= '9')
            {
                digit = *p - '0';
            }

            else if (*p >= 'a' && *p <= 'f')
            {
                digit = *p - 'a' + 10;
            }

            else if (*p >= 'A' && *p <= 'F')
            {
                digit = *p - 'A' + 10;
            }

            else
            {
                return false;
            }

            if (value > (UINT32_MAX - digit) / 16)
            {
                return false;
            }

            value = value * 16 + digit;
        }

        *address = value;
        return value == QMI_ADDRESS_LOW || value == QMI_ADDRESS_HIGH;
    }

    return process_parse_int(text, address) && (*address == QMI_ADDRESS_LOW || *address == QMI_ADDRESS_HIGH);
}

static bool parse(int argc, char **argv, struct qmi_config *config)
{
    for (int i = 1; i < argc; i++)
    {
        uint32_t *number = NULL;
        if (option(argv[i], "--i2c", NULL))
        {
            number = &config->bus;
        }

        else if (option(argv[i], "--sda", NULL))
        {
            number = &config->sda;
        }

        else if (option(argv[i], "--scl", NULL))
        {
            number = &config->scl;
        }

        else if (option(argv[i], "--irq", NULL))
        {
            number = &config->irq;
        }

        else if (option(argv[i], "--baud", NULL))
        {
            number = &config->baud;
        }

        else if (option(argv[i], "--poll", NULL))
        {
            number = &config->poll;
        }

        else if (option(argv[i], "--acc", "--accel"))
        {
            number = &config->accel;
        }

        else if (option(argv[i], "--gyro", NULL))
        {
            number = &config->gyro;
        }

        else if (option(argv[i], "--odr", NULL))
        {
            number = &config->odr;
        }

        else if (option(argv[i], "--address", NULL))
        {
            if (i + 1 >= argc || !parse_address(argv[i + 1], &config->address))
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

        else if (option(argv[i], "--no-lpf", NULL))
        {
            config->lpf = false;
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

        if (number == &config->irq && *number == QMI_PIN_NONE)
        {
            return false;
        }

        i++;
    }

    if (config->bus > 1 || !pin_valid(config->bus, config->sda, false) || !pin_valid(config->bus, config->scl, true) ||
        (config->irq != QMI_PIN_NONE && (config->irq >= NUM_BANK0_GPIOS || config->irq == config->sda || config->irq == config->scl)) ||
        config->baud < 10000 || config->baud > 400000 || config->poll < 10 || config->poll > 1000 ||
        (config->accel != 2 && config->accel != 4 && config->accel != 8 && config->accel != 16) ||
        (config->gyro != 16 && config->gyro != 32 && config->gyro != 64 && config->gyro != 128 &&
         config->gyro != 256 && config->gyro != 512 && config->gyro != 1024 && config->gyro != 2048) ||
        (config->odr != 28 && config->odr != 56 && config->odr != 112 && config->odr != 224 &&
         config->odr != 448 && config->odr != 896 && config->odr != 1794 && config->odr != 3587 && config->odr != 7174) ||
        !config->key || !*config->key || strlen(config->key) + sizeof ":revision" > SHARED_KEY_SIZE)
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

static bool read_registers(struct qmi_config *config, uint8_t reg, uint8_t *data, size_t length)
{
    if (!kernel_bus_lock(KERNEL_BUS_I2C, config->bus))
    {
        return false;
    }

    if (!gpio_get(config->sda) || !gpio_get(config->scl))
    {
        config->last_write = -1;
        config->last_read = -1;
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    config->i2c.restart_on_next = false;
    config->last_write = i2c_write_blocking(&config->i2c, config->address, &reg, 1, true);
    config->last_read = config->last_write == 1 ? i2c_read_blocking(&config->i2c, config->address, data, length, false) : -1;
    kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
    return config->last_write == 1 && config->last_read == (int)length;
}

static bool write_register(struct qmi_config *config, uint8_t reg, uint8_t value)
{
    if (!kernel_bus_lock(KERNEL_BUS_I2C, config->bus))
    {
        return false;
    }

    if (!gpio_get(config->sda) || !gpio_get(config->scl))
    {
        config->last_write = -1;
        kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
        return false;
    }

    uint8_t data[] = {reg, value};
    config->i2c.restart_on_next = false;
    config->last_write = i2c_write_blocking(&config->i2c, config->address, data, sizeof data, false);
    kernel_bus_unlock(KERNEL_BUS_I2C, config->bus);
    return config->last_write == (int)sizeof data;
}

static unsigned accel_code(uint32_t range)
{
    return range == 2 ? 0 : range == 4 ? 1
                        : range == 8   ? 2
                                       : 3;
}

static unsigned gyro_code(uint32_t range)
{
    return range == 16 ? 0 : range == 32 ? 1
                         : range == 64   ? 2
                         : range == 128  ? 3
                         : range == 256  ? 4
                         : range == 512  ? 5
                         : range == 1024 ? 6
                                         : 7;
}

static unsigned odr_code(uint32_t odr)
{
    return odr == 7174 ? 0 : odr == 3587 ? 1
                         : odr == 1794   ? 2
                         : odr == 896    ? 3
                         : odr == 448    ? 4
                         : odr == 224    ? 5
                         : odr == 112    ? 6
                         : odr == 56     ? 7
                                         : 8;
}

static bool initialize(struct qmi_config *config)
{
    uint8_t id = 0;
    if (config->address == QMI_ADDRESS_AUTO)
    {
        config->address = QMI_ADDRESS_LOW;
        if (!read_registers(config, QMI_WHO_AM_I, &id, 1) || id != QMI_CHIP_ID)
        {
            config->address = QMI_ADDRESS_HIGH;
            if (!read_registers(config, QMI_WHO_AM_I, &id, 1) || id != QMI_CHIP_ID)
            {
                return false;
            }
        }
    }

    else if (!read_registers(config, QMI_WHO_AM_I, &id, 1) || id != QMI_CHIP_ID)
    {
        return false;
    }

    if (!read_registers(config, QMI_REVISION, &config->revision, 1) ||
        !write_register(config, QMI_CTRL7, 0) ||
        !write_register(config, QMI_CTRL1, 0x40 | (config->irq != QMI_PIN_NONE ? 0x10 : 0)) ||
        !write_register(config, QMI_CTRL2, (accel_code(config->accel) << 4) | odr_code(config->odr)) ||
        !write_register(config, QMI_CTRL3, (gyro_code(config->gyro) << 4) | odr_code(config->odr)) ||
        !write_register(config, QMI_CTRL5, config->lpf ? 0x11 : 0) ||
        !write_register(config, QMI_CTRL7, 0x03))
    {
        return false;
    }

    return true;
}

static int16_t signed16(const uint8_t *data)
{
    uint16_t value = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    return value & 0x8000 ? (int16_t)((int32_t)value - 0x10000) : (int16_t)value;
}

static float degrees(float radians)
{
    float value = radians * (180.0f / 3.14159265358979323846f);
    if (value < 0.0f)
    {
        value += 360.0f;
    }

    return value == 0.0f || value >= 360.0f ? 0.0f : value;
}

static bool tilt_angles(float ax, float ay, float az, float *roll, float *pitch)
{
    if (ax * ax + ay * ay + az * az < 0.01f)
    {
        return false;
    }

    *roll = degrees(atan2f(ay, az));
    *pitch = degrees(atan2f(-ax, sqrtf(ay * ay + az * az)));
    return true;
}

static bool publish(struct qmi_config *config, const char *suffix, enum shared_type type, const void *value, size_t length, bool register_only)
{
    char key[SHARED_KEY_SIZE];
    snprintf(key, sizeof key, "%s:%s", config->key, suffix);
    if (register_only)
    {
        return shared_register_result(key, type, 0) == SHARED_OK;
    }

    if (shared_publish_result(key, value, length) != SHARED_OK)
    {
        process_message(SEVERITY_ERROR, "[%s] publication failed for %s", config->key, suffix);
        return false;
    }

    return true;
}

static bool register_values(struct qmi_config *config)
{
    static const char *const raw[] = {"ax_raw", "ay_raw", "az_raw", "gx_raw", "gy_raw", "gz_raw"};
    static const char *const scaled[] = {"ax", "ay", "az", "gx", "gy", "gz"};
    for (unsigned i = 0; i < 6; i++)
    {
        if (!publish(config, raw[i], SHARED_TYPE_I16, NULL, 0, true) ||
            !publish(config, scaled[i], SHARED_TYPE_F32, NULL, 0, true))
        {
            return false;
        }
    }

    return publish(config, "temp", SHARED_TYPE_F32, NULL, 0, true) &&
           publish(config, "roll", SHARED_TYPE_F32, NULL, 0, true) &&
           publish(config, "pitch", SHARED_TYPE_F32, NULL, 0, true) &&
           publish(config, "status", SHARED_TYPE_U8, NULL, 0, true) &&
           publish(config, "address", SHARED_TYPE_U8, NULL, 0, true) &&
           publish(config, "revision", SHARED_TYPE_U8, NULL, 0, true);
}

static bool sample(struct qmi_config *config)
{
    uint8_t status = 0;
    float values[6] = {0};
    if (!read_registers(config, QMI_STATUS0, &status, 1))
    {
        return false;
    }

    if (!publish(config, "status", SHARED_TYPE_U8, &status, sizeof status, false))
    {
        return false;
    }

    if (!(status & 3))
    {
        return true;
    }

    uint8_t data[14];
    if ((status & 3) == 3)
    {
        if (!read_registers(config, QMI_TEMP, data, sizeof data))
        {
            return false;
        }
    }

    else
    {
        if (!read_registers(config, QMI_TEMP, data, 2))
        {
            return false;
        }

        if (status & 1)
        {
            if (!read_registers(config, QMI_ACCEL, data + 2, 6))
            {
                return false;
            }
        }

        if (status & 2)
        {
            if (!read_registers(config, QMI_GYRO, data + 8, 6))
            {
                return false;
            }
        }
    }

    int16_t temperature = signed16(data);
    float temp = (float)temperature / 256.0f;
    if (!publish(config, "temp", SHARED_TYPE_F32, &temp, sizeof temp, false))
    {
        return false;
    }

    static const char *const raw[] = {"ax_raw", "ay_raw", "az_raw", "gx_raw", "gy_raw", "gz_raw"};
    static const char *const scaled[] = {"ax", "ay", "az", "gx", "gy", "gz"};
    for (unsigned i = 0; i < 6; i++)
    {
        if ((i < 3 && !(status & 1)) || (i >= 3 && !(status & 2)))
        {
            continue;
        }

        int16_t raw_value = signed16(data + 2 + i * 2);
        float value = i < 3 ? (float)raw_value / (32768.0f / (float)config->accel) : (float)raw_value / (32768.0f / (float)config->gyro);
        values[i] = value;
        if (!publish(config, raw[i], SHARED_TYPE_I16, &raw_value, sizeof raw_value, false) ||
            !publish(config, scaled[i], SHARED_TYPE_F32, &value, sizeof value, false))
        {
            return false;
        }
    }

    if (status & 1)
    {
        float roll, pitch;
        if (tilt_angles(values[0], values[1], values[2], &roll, &pitch) &&
            (!publish(config, "roll", SHARED_TYPE_F32, &roll, sizeof roll, false) ||
             !publish(config, "pitch", SHARED_TYPE_F32, &pitch, sizeof pitch, false)))
        {
            return false;
        }
    }

    if ((status & 3) == 3)
    {
        process_printf("ax=%.3f ay=%.3f az=%.3f gx=%.2f gy=%.2f gz=%.2f temp=%.2f\n",
                       (double)values[0], (double)values[1], (double)values[2],
                       (double)values[3], (double)values[4], (double)values[5], (double)temp);
    }

    return true;
}

static int main(int argc, char **argv)
{
    struct qmi_config config = {
        .bus = 0,
        .sda = QMI_PIN_NONE,
        .scl = QMI_PIN_NONE,
        .irq = QMI_PIN_NONE,
        .address = QMI_ADDRESS_AUTO,
        .baud = QMI_DEFAULT_BAUD,
        .poll = QMI_DEFAULT_POLL,
        .accel = 8,
        .gyro = 512,
        .odr = 112,
        .lpf = true,
        .key = "qmi8658a",
        .last_write = -1,
        .last_read = -1,
    };
    if (!parse(argc, argv, &config))
    {
        process_print(app_qmi8658a.usage);
        return EXIT_FAILURE;
    }

    if (!register_values(&config))
    {
        process_message(SEVERITY_ERROR, "[%s] shared registration failed", config.key);
        return EXIT_FAILURE;
    }

    if (!kernel_bus_lock(KERNEL_BUS_I2C, config.bus))
    {
        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    uint32_t actual = kernel_i2c_init(config.bus, config.baud);
    kernel_bus_unlock(KERNEL_BUS_I2C, config.bus);
    if (!actual)
    {
        process_message(SEVERITY_ERROR, "[%s] I2C%lu initialization failed", config.key, (unsigned long)config.bus);
        return EXIT_FAILURE;
    }

    kernel_gpio_set_function(config.sda, GPIO_FUNC_I2C);
    kernel_gpio_set_function(config.scl, GPIO_FUNC_I2C);
    kernel_gpio_pulls(config.sda, true, false);
    kernel_gpio_pulls(config.scl, true, false);
    config.i2c.hw = config.bus == 0 ? i2c0_hw : i2c1_hw;

    if (!initialize(&config))
    {
        if (!process_cancelled())
        {
            process_message(SEVERITY_ERROR, "[%s] QMI8658A not found/configured on I2C%lu addr=0x%02x write=%d read=%d",
                            config.key, (unsigned long)config.bus, (unsigned)config.address, config.last_write, config.last_read);
        }

        return process_cancelled() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    uint8_t address = config.address;
    if (!publish(&config, "address", SHARED_TYPE_U8, &address, sizeof address, false) ||
        !publish(&config, "revision", SHARED_TYPE_U8, &config.revision, sizeof config.revision, false))
    {
        process_message(SEVERITY_ERROR, "[%s] metadata publication failed", config.key);
        return EXIT_FAILURE;
    }

    uint32_t irq = 0;
    if (config.irq != QMI_PIN_NONE)
    {
        kernel_gpio_init(config.irq);
        gpio_set_dir(config.irq, GPIO_IN);
        irq = kernel_gpio_irq_open(config.irq, KERNEL_GPIO_IRQ_RISE);
        if (!irq)
        {
            process_message(SEVERITY_WARNING, "[%s] IRQ unavailable; using polling", config.key);
        }
    }

    process_message(SEVERITY_NORMAL, "[%s] I2C%lu addr=0x%02x rev=0x%02x accel=%lu g gyro=%lu dps ODR=%lu Hz poll=%lu ms IRQ=%ld",
                    config.key, (unsigned long)config.bus, (unsigned)config.address, (unsigned)config.revision,
                    (unsigned long)config.accel, (unsigned long)config.gyro, (unsigned long)config.odr,
                    (unsigned long)config.poll, irq ? (long)config.irq : -1);
    bool failed = false;
    while (!process_cancelled())
    {
        if (!sample(&config))
        {
            if (!failed && !process_cancelled())
            {
                process_message(SEVERITY_WARNING, "[%s] sample failed (write=%d read=%d)", config.key, config.last_write, config.last_read);
            }

            failed = true;
        }

        else
        {
            failed = false;
        }

        if (irq)
        {
            kernel_gpio_irq_wait(irq, config.poll);
        }

        else
        {
            process_sleep(config.poll);
        }
    }

    if (irq)
    {
        kernel_gpio_irq_close(irq);
    }

    return EXIT_SUCCESS;
}

const struct process app_qmi8658a = {
    .name = "qmi8658a",
    .help = "Read QMI8658A accelerometer, gyroscope and temperature",
    .usage = "usage: qmi8658a\n"
             "    --sda <pin>\n"
             "    --scl <pin>\n"
             "    [--i2c <0|1> (default 0)]\n"
             "    [--address <auto|0x6a|0x6b|106|107> (default auto)]\n"
             "    [--baud <10000-400000> (default 400000)]\n"
             "    [--poll <10-1000 ms> (default 100)]\n"
             "    [--acc <2|4|8|16> (default 8 g)]\n"
             "    [--gyro <16|32|64|128|256|512|1024|2048> (default 512 dps)]\n"
             "    [--odr <28|56|112|224|448|896|1794|3587|7174> (default 112 Hz)]\n"
             "    [--irq <pin>] [--no-lpf]\n"
             "    [--key <prefix> (default qmi8658a)]\n",
    .stack_size = 1024,
    .entry = main,
};
