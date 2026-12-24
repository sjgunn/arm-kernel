#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define main hx711_main
#include "../src/apps/drivers/hx711.c"
#undef main

static struct kernel_pio_config config;
static bool opened, stopped, fail_open, fail_register;
static unsigned reads, publishes, closes, sleeps, gpio_inits;
static uint32_t samples[4], sample_count;
static int32_t published[4];
static char output[1024];
static char messages[1024];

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
    assert(pin == 4 || pin == 5);
    gpio_inits++;
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert((pin == 4 && out) || (pin == 5 && !out));
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin == 4 && !value);
}

void gpio_pull_down(unsigned pin)
{
    assert(pin == 4);
}

bool gpio_get(unsigned pin)
{
    (void)pin;
    assert(0);
    return false;
}

enum shared_status shared_register_result(const char *key, enum shared_type type, size_t max_len)
{
    assert(strcmp(key, "test") == 0 && type == SHARED_TYPE_I32 && !max_len);
    return fail_register ? SHARED_INVALID : SHARED_OK;
}

enum shared_status shared_publish_result(const char *key, const void *value, size_t len)
{
    assert(strcmp(key, "test") == 0 && len == sizeof(int32_t));
    assert(publishes < sizeof published / sizeof published[0]);
    memcpy(&published[publishes++], value, len);
    return SHARED_OK;
}

uint32_t kernel_pio_open(const struct kernel_pio_config *value)
{
    config = *value;
    if (fail_open)
    {
        return 0;
    }

    opened = true;
    return 7;
}

bool kernel_pio_read(uint32_t handle, uint32_t *value)
{
    assert(handle == 7 && value);
    if (reads < sample_count)
    {
        *value = samples[reads++];
        return true;
    }

    stopped = true;
    return false;
}

bool kernel_pio_close(uint32_t handle)
{
    assert(handle == 7);
    closes++;
    return true;
}

bool process_cancelled(void)
{
    return stopped;
}

void process_sleep(uint32_t ms)
{
    assert(ms == HX711_POLL_MS);
    sleeps++;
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

void process_message(enum severity severity, const char *format, ...)
{
    (void)severity;
    size_t used = strlen(messages);
    va_list args;
    va_start(args, format);
    int length = vsnprintf(messages + used, sizeof messages - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof messages - used);
}

static void reset(void)
{
    memset(&config, 0, sizeof config);
    opened = stopped = fail_open = fail_register = false;
    reads = publishes = closes = sleeps = gpio_inits = sample_count = 0;
    output[0] = '\0';
    messages[0] = '\0';
}

int main(void)
{
    reset();
    char *args[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test"};
    samples[0] = 0x000001;
    samples[1] = 0x7fffff;
    samples[2] = 0x800000;
    samples[3] = 0xffffff;
    sample_count = 4;
    assert(app_hx711.entry(6, args) == EXIT_SUCCESS);
    assert(opened && closes == 1 && sleeps == 1 && gpio_inits == 2);
    assert(config.set_pin == 4 && config.in_pin == 5 && config.initial_x == 0);
    assert(config.length == 12 && config.origin == -1 && config.push_threshold == 24);
    assert(!config.shift_right && !config.autopush && config.instructions == hx711_program);
    assert(publishes == 4 && published[0] == 1 && published[1] == 8388607 && published[2] == -8388608 && published[3] == -1);
    assert(strstr(output, "Key test = -1"));
    assert(strstr(messages, "PIO = 1, SM = 2, Handle = 7"));

    reset();
    char *gain32[] = {"hx711", "--data_pin", "5", "test", "--gain", "32", "--clock_pin", "4"};
    assert(app_hx711.entry(8, gain32) == EXIT_SUCCESS && config.initial_x == 1);
    reset();
    char *gain64[] = {"hx711", "test", "--gain", "64", "--clock_pin", "4", "--data_pin", "5"};
    assert(app_hx711.entry(8, gain64) == EXIT_SUCCESS && config.initial_x == 2);
    reset();
    char *positional_gain[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "32"};
    assert(app_hx711.entry(7, positional_gain) == EXIT_SUCCESS && config.initial_x == 1);
    reset();
    char *named_key[] = {"hx711", "--key", "test", "--data_pin", "5", "--clock_pin", "4"};
    assert(app_hx711.entry(7, named_key) == EXIT_SUCCESS);
    assert(strstr(messages, "Key = test, PIO = 1, SM = 2, Handle = 7"));
    reset();
    char *named_key_gain[] = {"hx711", "--gain", "64", "--key", "test", "--data_pin", "5", "--clock_pin", "4"};
    assert(app_hx711.entry(9, named_key_gain) == EXIT_SUCCESS && config.initial_x == 2);

    reset();
    char *invalid[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "--gain", "16"};
    assert(app_hx711.entry(8, invalid) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *same[] = {"hx711", "--clock_pin", "4", "--data_pin", "4", "test"};
    assert(app_hx711.entry(6, same) == EXIT_FAILURE && !opened);
    reset();
    char *missing[] = {"hx711", "--clock_pin", "4", "test"};
    assert(app_hx711.entry(4, missing) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *missing_value[] = {"hx711", "--clock_pin", "--data_pin", "5", "test"};
    assert(app_hx711.entry(5, missing_value) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *missing_key[] = {"hx711", "--clock_pin", "4", "--data_pin", "5"};
    assert(app_hx711.entry(5, missing_key) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *missing_named_key[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "--key"};
    assert(app_hx711.entry(6, missing_named_key) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *duplicate_key[] = {"hx711", "--key", "test", "--clock_pin", "4", "--data_pin", "5", "--key", "test"};
    assert(app_hx711.entry(9, duplicate_key) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *mixed_key[] = {"hx711", "test", "--clock_pin", "4", "--data_pin", "5", "--key", "test"};
    assert(app_hx711.entry(8, mixed_key) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *missing_gain[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "--gain"};
    assert(app_hx711.entry(7, missing_gain) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *duplicate[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "--clock_pin", "4"};
    assert(app_hx711.entry(8, duplicate) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *unknown[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "--unknown"};
    assert(app_hx711.entry(7, unknown) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *old_style[] = {"hx711", "4", "5", "test"};
    assert(app_hx711.entry(4, old_style) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    char *bad_pin[] = {"hx711", "--clock_pin", "30", "--data_pin", "5", "test"};
    assert(app_hx711.entry(6, bad_pin) == EXIT_FAILURE && !opened && strstr(output, "Invalid clock pin"));
    reset();
    char *bad_data[] = {"hx711", "--clock_pin", "4", "--data_pin", "bad", "test"};
    assert(app_hx711.entry(6, bad_data) == EXIT_FAILURE && !opened && strstr(output, "Invalid data pin"));
    reset();
    char *extra[] = {"hx711", "--clock_pin", "4", "--data_pin", "5", "test", "--gain", "64", "extra"};
    assert(app_hx711.entry(9, extra) == EXIT_FAILURE && !opened && strstr(output, "usage"));
    reset();
    fail_open = true;
    assert(app_hx711.entry(6, args) == EXIT_FAILURE && !opened);
    reset();
    fail_register = true;
    assert(app_hx711.entry(6, args) == EXIT_FAILURE && !opened);

    assert(hx711_program[0] == 0x2020 && hx711_program[3] == 0x4101);
    assert(hx711_program[5] == 0x0082 && hx711_program[6] == 0x8040 && hx711_program[10] == 0x0088);
    puts("HX711 tests passed");
}
