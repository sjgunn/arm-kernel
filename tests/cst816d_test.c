#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main cst816d_main
#include "../src/apps/drivers/cst816d.c"
#undef main

static struct i2c_hw
{
    unsigned bus;
} buses[2] = {{0}, {1}};
i2c_hw_t *i2c0_hw = &buses[0];
i2c_hw_t *i2c1_hw = &buses[1];

static bool stopped, idle, fail_sample, fail_config, pin_functions, fail_irq;
static bool bus_locked;
static unsigned reads, writes, polls, publications, reset_count, irq_waits, irq_closes, fail_after;
static uint32_t requested_baud;
static uint32_t wait_timeouts[3];
static unsigned expected_irq;
static uint8_t reg, chip, samples[3][6];
static bool reset_values[3];
static bool pressed;
static uint16_t x, y;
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

uint32_t kernel_i2c_init(unsigned bus, uint32_t baudrate)
{
    assert(bus_locked && bus == 0 && baudrate >= 10000 && baudrate <= 400000);
    requested_baud = baudrate;
    return baudrate;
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

void gpio_set_function(unsigned pin, unsigned function)
{
    assert((pin == 12 || pin == 13) && function == GPIO_FUNC_I2C);
    pin_functions = true;
}

void gpio_pull_up(unsigned pin)
{
    assert(pin == 12 || pin == 13);
}

void gpio_init(unsigned pin)
{
    assert(pin == 20 || pin == expected_irq);
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert((pin == 20 && out) || (pin == expected_irq && !out));
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin == 20 && reset_count < 3);
    reset_values[reset_count++] = value;
}

bool gpio_get(unsigned pin)
{
    assert(pin == 12 || pin == 13);
    return idle;
}

uint32_t kernel_gpio_irq_open(unsigned pin, uint32_t events)
{
    assert(pin == expected_irq && events == (KERNEL_GPIO_IRQ_RISE | KERNEL_GPIO_IRQ_FALL));
    return fail_irq ? 0 : pin + 1;
}

bool kernel_gpio_irq_wait(uint32_t handle, uint32_t timeout_ms)
{
    assert(handle == expected_irq + 1 && timeout_ms == (pressed ? 20 : CST816D_POLL_MS));
    if (irq_waits < 3)
    {
        wait_timeouts[irq_waits] = timeout_ms;
    }

    irq_waits++;
    if (reads == 3 || (fail_sample && irq_waits >= 2))
    {
        stopped = true;
    }

    return true;
}

bool kernel_gpio_irq_close(uint32_t handle)
{
    assert(handle == expected_irq + 1);
    irq_closes++;
    return true;
}

int i2c_write_blocking(i2c_inst_t *i2c, uint8_t address, const uint8_t *data, size_t length, bool nostop)
{
    assert(bus_locked && i2c->hw == i2c0_hw && address == 0x15);
    if (length == 1)
    {
        assert(nostop && !i2c->restart_on_next);
        reg = data[0];
        i2c->restart_on_next = true;
        return 1;
    }

    assert(length == 2 && !nostop);
    writes++;
    if (writes == 1)
    {
        assert(data[0] == 0xfe && data[1] == 1);
    }

    else if (writes == 2)
    {
        assert(data[0] == 0xfa && data[1] == 0x41);
    }

    else if (writes == 3)
    {
        assert(data[0] == 0xed && data[1] == 1);
    }

    else
    {
        assert(data[0] == 0xee && data[1] == 1);
    }

    i2c->restart_on_next = false;
    if (fail_config)
    {
        return 1;
    }

    return 2;
}

int i2c_read_blocking(i2c_inst_t *i2c, uint8_t address, uint8_t *data, size_t length, bool nostop)
{
    assert(bus_locked && i2c->hw == i2c0_hw && address == 0x15 && !nostop && i2c->restart_on_next);
    i2c->restart_on_next = false;
    if (reg == 0xa7)
    {
        assert(length == 1);
        data[0] = chip;
        return 1;
    }

    assert(reg == 1 && length == 6);
    if (fail_sample && reads >= fail_after)
    {
        return -1;
    }

    assert(reads < 3);
    memcpy(data, samples[reads++], length);
    return (int)length;
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    (void)max_len;
    if (strcmp(key, "cst816d:touch") == 0)
    {
        assert(type == SHARED_TYPE_BOOL);
    }

    else
    {
        assert((strcmp(key, "cst816d:x") == 0 || strcmp(key, "cst816d:y") == 0) && type == SHARED_TYPE_U16);
    }

    return SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t length)
{
    publications++;
    if (strcmp(key, "cst816d:touch") == 0)
    {
        assert(length == sizeof(bool));
        memcpy(&pressed, value, length);
    }

    else if (strcmp(key, "cst816d:x") == 0)
    {
        assert(length == sizeof(uint16_t));
        memcpy(&x, value, length);
    }

    else
    {
        assert(strcmp(key, "cst816d:y") == 0 && length == sizeof(uint16_t));
        memcpy(&y, value, length);
    }

    return SHARED_OK;
}

bool process_cancelled(void)
{
    return stopped;
}

void process_sleep(uint32_t ms)
{
    if (writes == 0 && reads == 0)
    {
        assert(ms == 100);
        polls++;
        return;
    }

    assert(ms == (pressed ? 20 : CST816D_POLL_MS));
    if (polls > 0 && polls <= 3)
    {
        wait_timeouts[polls - 1] = ms;
    }

    if (reads == 3 || (fail_sample && polls >= 2))
    {
        stopped = true;
    }

    polls++;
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

void process_print(const char *text)
{
    assert(strlen(output) + strlen(text) < sizeof output);
    strcat(output, text);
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
    stopped = fail_sample = fail_config = pin_functions = fail_irq = bus_locked = false;
    idle = true;
    reads = writes = polls = publications = reset_count = irq_waits = irq_closes = 0;
    fail_after = 0;
    requested_baud = 0;
    expected_irq = 29;
    memset(wait_timeouts, 0, sizeof wait_timeouts);
    chip = 0xb6;
    pressed = false;
    x = y = 0;
    output[0] = '\0';
    memset(samples, 0, sizeof samples);
}

static int run_with_pins(int argc, char **argv)
{
    char *full[32] = {argv[0]};
    int count = 1;
    bool sda = false, scl = false;
    for (int i = 1; i < argc; i++)
    {
        sda |= strcmp(argv[i], "--sda") == 0;
        scl |= strcmp(argv[i], "--scl") == 0;
    }

    if (!sda)
    {
        full[count++] = "--sda";
        full[count++] = "12";
    }

    if (!scl)
    {
        full[count++] = "--scl";
        full[count++] = "13";
    }

    for (int i = 1; i < argc; i++)
    {
        full[count++] = argv[i];
    }

    return app_cst816d.entry(count, full);
}

int main(void)
{
    reset();
    samples[0][1] = 1;
    samples[0][2] = 0;
    samples[0][3] = 100;
    samples[0][4] = 0;
    samples[0][5] = 150;
    samples[1][1] = 1;
    samples[1][3] = 0;
    samples[1][5] = 200;
    samples[2][1] = 0;
    char *args[] = {"cst816d", "--irq", "29"};
    assert(run_with_pins(3, args) == EXIT_SUCCESS);
    assert(pin_functions && writes == 4 && reads == 3 && !pressed && x == 0 && y == 200);
    assert(strstr(output, "I2C0 SDA=12 SCL=13"));
    assert(reset_count == 0);
    assert(irq_waits == 3 && irq_closes == 1);
    assert(wait_timeouts[0] == 20 && wait_timeouts[1] == 20 && wait_timeouts[2] == CST816D_POLL_MS);
    assert(requested_baud == 400000);
    reset();
    char *baud_args[] = {"cst816d", "--baud", "100000", "--irq", "29"};
    assert(run_with_pins(5, baud_args) == EXIT_SUCCESS && requested_baud == 100000);
    assert(strstr(output, "Baud=100000"));
    reset();
    char *min_baud[] = {"cst816d", "--baud", "10000", "--irq", "29"};
    assert(run_with_pins(5, min_baud) == EXIT_SUCCESS && requested_baud == 10000);
    reset();
    char *low_baud[] = {"cst816d", "--baud", "9999", "--irq", "29"};
    assert(run_with_pins(5, low_baud) == EXIT_FAILURE && strstr(output, "Invalid baudrate") && !requested_baud);
    reset();
    char *high_baud[] = {"cst816d", "--baud", "400001", "--irq", "29"};
    assert(run_with_pins(5, high_baud) == EXIT_FAILURE && strstr(output, "Invalid baudrate") && !requested_baud);
    reset();
    char *missing_baud[] = {"cst816d", "--irq", "29", "--baud"};
    assert(run_with_pins(4, missing_baud) == EXIT_FAILURE && strstr(output, "Missing option value") && !requested_baud);
    reset();
    chip = 0;
    assert(run_with_pins(3, args) == EXIT_FAILURE && strstr(output, "Controller not found"));
    assert(strstr(output, "chip=0x00 write=1 read=1"));
    assert(writes == 0 && publications == 0);
    reset();
    idle = false;
    assert(run_with_pins(3, args) == EXIT_FAILURE && strstr(output, "Controller not found"));
    assert(strstr(output, "SDA=0 SCL=0"));
    reset();
    char *reset_args[] = {"cst816d", "--irq", "29", "--reset", "20"};
    assert(run_with_pins(5, reset_args) == EXIT_SUCCESS);
    assert(reset_count == 3 && reset_values[0] && !reset_values[1] && reset_values[2]);
    reset();
    fail_sample = true;
    assert(run_with_pins(3, args) == EXIT_SUCCESS && !strstr(output, "I2C read failed"));
    reset();
    fail_sample = true;
    fail_after = 1;
    samples[0][1] = 1;
    samples[0][3] = 10;
    samples[0][5] = 20;
    assert(run_with_pins(3, args) == EXIT_SUCCESS && !pressed && strstr(output, "I2C read failed"));
    reset();
    fail_irq = true;
    assert(run_with_pins(3, args) == EXIT_SUCCESS && strstr(output, "using polling"));
    assert(!irq_waits && !irq_closes);
    reset();
    char *no_irq[] = {"cst816d", "--no-irq"};
    assert(run_with_pins(2, no_irq) == EXIT_SUCCESS && !irq_waits && !irq_closes);
    reset();
    fail_config = true;
    assert(run_with_pins(3, args) == EXIT_SUCCESS && writes == 4 && reads == 3);
    assert(strstr(output, "Register 0xfe write returned 1/2; continuing"));
    reset();
    char *bad[] = {"cst816d", "--sda", "13", "--irq", "29"};
    assert(run_with_pins(5, bad) == EXIT_FAILURE && strstr(output, "Invalid SDA"));
    reset();
    char *missing_irq[] = {"cst816d"};
    assert(run_with_pins(1, missing_irq) == EXIT_FAILURE && strstr(output, "Missing IRQ") && !requested_baud);
    reset();
    char *both_irq[] = {"cst816d", "--irq", "29", "--no-irq"};
    assert(run_with_pins(4, both_irq) == EXIT_FAILURE && strstr(output, "Invalid IRQ"));
    reset();
    char *missing_reset[] = {"cst816d", "--irq", "29", "--reset"};
    assert(run_with_pins(4, missing_reset) == EXIT_FAILURE && strstr(output, "Missing option value"));
    reset();
    expected_irq = 28;
    char *custom_irq[] = {"cst816d", "--irq", "28"};
    assert(run_with_pins(3, custom_irq) == EXIT_SUCCESS && irq_waits == 3 && irq_closes == 1);
    assert(cst816d_pin_valid(1, 14, false) && cst816d_pin_valid(1, 15, true));
    puts("CST816D tests passed");
}
