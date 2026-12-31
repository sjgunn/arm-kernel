#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main qmi8658a_main
#include "../src/apps/drivers/qmi8658a.c"
#undef main

static struct i2c_hw
{
    unsigned bus;
} buses[2] = {{0}, {1}};
i2c_hw_t *i2c0_hw = &buses[0];
i2c_hw_t *i2c1_hw = &buses[1];

static bool stopped, bus_locked, fail_low, irq_enabled;
static unsigned polls, writes, reads, registrations, publications, irq_opens, irq_waits, irq_closes;
static uint8_t reg, registers[256], address, status = 3;
static uint32_t baud;
static const char *expected_key = "qmi8658a";
static int16_t raw[6];
static float scaled[6], temperature;
static float roll, pitch;
static uint8_t published_status, published_address, published_revision;
static char output[2048];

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
    assert(bus == KERNEL_BUS_I2C && index == 0 && !bus_locked);
    bus_locked = true;
    return true;
}

bool kernel_bus_unlock(enum kernel_bus bus, unsigned index)
{
    assert(bus == KERNEL_BUS_I2C && index == 0 && bus_locked);
    bus_locked = false;
    return true;
}

uint32_t kernel_i2c_init(unsigned bus, uint32_t baudrate)
{
    assert(bus == 0 && bus_locked && baudrate >= 10000 && baudrate <= 400000);
    baud = baudrate;
    return baudrate;
}

void gpio_set_function(unsigned pin, unsigned function)
{
    assert((pin == 12 || pin == 13) && function == GPIO_FUNC_I2C);
}

bool kernel_gpio_set_function(unsigned pin, unsigned function)
{
    gpio_set_function(pin, function);
    return true;
}

void gpio_pull_up(unsigned pin)
{
    assert(pin == 12 || pin == 13);
}

bool kernel_gpio_pulls(unsigned pin, bool up, bool down)
{
    assert((pin == 12 || pin == 13) && up && !down);
    return true;
}

void gpio_init(unsigned pin)
{
    assert(pin == 29);
}

bool kernel_gpio_init(unsigned pin)
{
    gpio_init(pin);
    return true;
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert(pin == 29 && !out);
}

void gpio_put(unsigned pin, bool value)
{
    (void)pin;
    (void)value;
}

bool gpio_get(unsigned pin)
{
    assert(pin == 12 || pin == 13);
    return true;
}

uint32_t kernel_gpio_irq_open(unsigned pin, uint32_t events)
{
    assert(irq_enabled && pin == 29 && events == KERNEL_GPIO_IRQ_RISE);
    irq_opens++;
    return pin + 1;
}

bool kernel_gpio_irq_wait(uint32_t handle, uint32_t timeout_ms)
{
    assert(handle == 30 && timeout_ms == 100);
    irq_waits++;
    if (irq_waits >= 2)
    {
        stopped = true;
    }

    return true;
}

bool kernel_gpio_irq_close(uint32_t handle)
{
    assert(handle == 30);
    irq_closes++;
    return true;
}

int i2c_write_blocking(i2c_inst_t *i2c, uint8_t target, const uint8_t *data, size_t length, bool nostop)
{
    assert(bus_locked && i2c->hw == i2c0_hw && !i2c->restart_on_next);
    address = target;
    if (target == QMI_ADDRESS_LOW && fail_low)
    {
        return -1;
    }

    if (length == 1)
    {
        assert(nostop);
        reg = data[0];
        i2c->restart_on_next = true;
        return 1;
    }

    assert(length == 2 && !nostop);
    registers[data[0]] = data[1];
    writes++;
    return 2;
}

int i2c_read_blocking(i2c_inst_t *i2c, uint8_t target, uint8_t *data, size_t length, bool nostop)
{
    assert(bus_locked && i2c->hw == i2c0_hw && i2c->restart_on_next && !nostop && target == address);
    i2c->restart_on_next = false;
    reads++;
    if (reg == QMI_WHO_AM_I)
    {
        assert(length == 1);
        data[0] = QMI_CHIP_ID;
    }

    else if (reg == QMI_REVISION)
    {
        assert(length == 1);
        data[0] = 0x68;
    }

    else if (reg == QMI_STATUS0)
    {
        assert(length == 1);
        data[0] = status;
    }

    else if (reg == QMI_TEMP)
    {
        assert(length == 14);
        static const uint8_t sample[] = {0x00, 0x19, 0x00, 0x10, 0x00, 0xf8, 0x00, 0x00, 0x40, 0x00, 0x80, 0xff, 0x00, 0x00};
        memcpy(data, sample, sizeof sample);
    }

    else
    {
        assert(0 && "unexpected register");
    }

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
    if (suffix(key, "ax_raw") || suffix(key, "ay_raw") || suffix(key, "az_raw") ||
        suffix(key, "gx_raw") || suffix(key, "gy_raw") || suffix(key, "gz_raw"))
    {
        assert(type == SHARED_TYPE_I16);
    }

    else if (suffix(key, "ax") || suffix(key, "ay") || suffix(key, "az") ||
             suffix(key, "gx") || suffix(key, "gy") || suffix(key, "gz") || suffix(key, "temp") ||
             suffix(key, "roll") || suffix(key, "pitch"))
    {
        assert(type == SHARED_TYPE_F32);
    }

    else
    {
        assert((suffix(key, "status") || suffix(key, "address") || suffix(key, "revision")) && type == SHARED_TYPE_U8);
    }

    registrations++;
    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    static const char *const raw_keys[] = {"ax_raw", "ay_raw", "az_raw", "gx_raw", "gy_raw", "gz_raw"};
    static const char *const scaled_keys[] = {"ax", "ay", "az", "gx", "gy", "gz"};
    for (unsigned i = 0; i < 6; i++)
    {
        if (suffix(key, raw_keys[i]))
        {
            assert(len == sizeof raw[i]);
            memcpy(&raw[i], value, len);
            publications++;
            return SHARED_OK;
        }

        if (suffix(key, scaled_keys[i]))
        {
            assert(len == sizeof scaled[i]);
            memcpy(&scaled[i], value, len);
            publications++;
            return SHARED_OK;
        }
    }

    assert(len == 1 || suffix(key, "temp") || suffix(key, "roll") || suffix(key, "pitch"));
    if (suffix(key, "temp"))
    {
        assert(len == sizeof temperature);
        memcpy(&temperature, value, len);
    }

    else if (suffix(key, "roll"))
    {
        assert(len == sizeof roll);
        memcpy(&roll, value, len);
    }

    else if (suffix(key, "pitch"))
    {
        assert(len == sizeof pitch);
        memcpy(&pitch, value, len);
    }

    else if (suffix(key, "status"))
    {
        published_status = *(const uint8_t *)value;
    }

    else if (suffix(key, "address"))
    {
        published_address = *(const uint8_t *)value;
    }

    else
    {
        assert(suffix(key, "revision"));
        published_revision = *(const uint8_t *)value;
    }

    publications++;
    return SHARED_OK;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 100);
    polls++;
    if (polls >= 2)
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

void process_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(output, sizeof output, format, args);
    va_end(args);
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
    stopped = bus_locked = irq_enabled = false;
    fail_low = true;
    polls = writes = reads = registrations = publications = irq_opens = irq_waits = irq_closes = 0;
    memset(registers, 0, sizeof registers);
    memset(raw, 0, sizeof raw);
    memset(scaled, 0, sizeof scaled);
    temperature = 0;
    roll = pitch = 0;
    published_status = published_address = published_revision = 0;
    status = 3;
    output[0] = '\0';
}

int main(void)
{
    float test_roll, test_pitch;
    assert(tilt_angles(0, 0, 1, &test_roll, &test_pitch) && test_roll == 0 && test_pitch == 0);
    assert(tilt_angles(0, 1, 0, &test_roll, &test_pitch) && test_roll > 89.99f && test_roll < 90.01f && test_pitch == 0);
    assert(!tilt_angles(0, 0, 0, &test_roll, &test_pitch));
    reset();
    char *invalid[] = {"qmi8658a", "--sda", "12"};
    assert(qmi8658a_main(3, invalid) == EXIT_FAILURE && strstr(output, "usage:"));

    char *auto_address[] = {"qmi8658a", "--sda", "12", "--scl", "13"};
    reset();
    assert(qmi8658a_main(sizeof auto_address / sizeof auto_address[0], auto_address) == EXIT_SUCCESS);
    assert(published_address == QMI_ADDRESS_HIGH && published_revision == 0x68 && published_status == 3);
    assert(registers[QMI_CTRL1] == 0x40 && registers[QMI_CTRL2] == 0x26 && registers[QMI_CTRL3] == 0x56 &&
           registers[QMI_CTRL5] == 0x11 && registers[QMI_CTRL7] == 0x03);
    assert(raw[0] == 4096 && raw[1] == -2048 && raw[3] == 64 && raw[4] == -128);
    assert(scaled[0] == 1.0f && scaled[1] == -0.5f && scaled[3] == 1.0f && scaled[4] == -2.0f && temperature == 25.0f);
    assert(registrations == 18 && publications >= 18 && baud == 400000 && polls == 2);
    assert(roll > 269.99f && roll < 270.01f && pitch > 296.5f && pitch < 296.6f);
    assert(strstr(output, "ax=1.000") && strstr(output, "gx=1.00"));

    char *irq_args[] = {"qmi8658a", "--sda", "12", "--scl", "13", "--address", "0x6a", "--irq", "29",
                        "--acc", "2", "--gyro", "2048", "--odr", "56", "--no-lpf", "--key", "imu"};
    reset();
    fail_low = false;
    expected_key = "imu";
    irq_enabled = true;
    assert(qmi8658a_main(sizeof irq_args / sizeof irq_args[0], irq_args) == EXIT_SUCCESS);
    assert(published_address == QMI_ADDRESS_LOW && registers[QMI_CTRL1] == 0x50 &&
           registers[QMI_CTRL2] == 0x07 && registers[QMI_CTRL3] == 0x77 && registers[QMI_CTRL5] == 0);
    assert(irq_opens == 1 && irq_waits == 2 && irq_closes == 1 && polls == 0);
    assert(scaled[0] == 0.25f && scaled[3] == 4.0f);

    char *no_data[] = {"qmi8658a", "--sda", "12", "--scl", "13", "--address", "107"};
    reset();
    expected_key = "qmi8658a";
    status = 0;
    assert(qmi8658a_main(sizeof no_data / sizeof no_data[0], no_data) == EXIT_SUCCESS);
    assert(published_address == QMI_ADDRESS_HIGH && published_status == 0 && publications == 4);
    puts("qmi8658a tests passed");
}
