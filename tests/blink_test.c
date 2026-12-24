#include <assert.h>
#include <stdio.h>
#include <string.h>

#define PICO_DEFAULT_LED_PIN 25
#define main blink_main
#include "../src/apps/blink.c"
#undef main

static bool cancelled, alarm_mode, fail_alarm;
static unsigned gpio_inits, gpio_direction, gpio_writes, alarm_created, alarm_cancelled, alarm_waits, sleeps;
static unsigned last_pin, last_value;
static char output[256];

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

bool process_cancelled(void)
{
    return cancelled;
}

void process_sleep(uint32_t ms)
{
    assert(ms == 10 || ms == 250);
    sleeps++;
    if (sleeps == 2)
    {
        cancelled = true;
    }
}

void process_print(const char *text)
{
    assert(strlen(output) + strlen(text) < sizeof output);
    strcat(output, text);
}

void gpio_init(unsigned pin)
{
    last_pin = pin;
    assert(pin == 25);
    gpio_inits++;
}

void gpio_set_dir(unsigned pin, bool out)
{
    assert(pin == 25 && out);
    gpio_direction++;
}

void gpio_put(unsigned pin, bool value)
{
    assert(pin == 25);
    gpio_writes++;
    last_value = value;
}

uint32_t kernel_alarm_create(uint32_t period)
{
    assert(period == 250);
    if (fail_alarm)
    {
        return 0;
    }

    alarm_created++;
    return 42;
}

bool kernel_alarm_wait(uint32_t id)
{
    assert(id == 42 && alarm_mode);
    alarm_waits++;
    if (alarm_waits == 2)
    {
        cancelled = true;
    }

    return true;
}

bool kernel_alarm_cancel(uint32_t id)
{
    assert(id == 42);
    alarm_cancelled++;
    return true;
}

static void reset(void)
{
    cancelled = alarm_mode = fail_alarm = false;
    gpio_inits = gpio_direction = gpio_writes = alarm_created = alarm_cancelled = alarm_waits = sleeps = 0;
    last_pin = last_value = 0;
    output[0] = '\0';
}

int main(void)
{
    reset();
    char *loop[] = {"blink", "10"};
    assert(app_blink.entry(2, loop) == EXIT_SUCCESS);
    assert(gpio_inits == 1 && gpio_direction == 1 && gpio_writes == 2 && sleeps == 2);
    assert(last_pin == 25 && last_value == 0 && !alarm_created);

    reset();
    alarm_mode = true;
    char *timed[] = {"blink", "--alarm"};
    assert(app_blink.entry(2, timed) == EXIT_SUCCESS);
    assert(alarm_created == 1 && alarm_waits == 2 && alarm_cancelled == 1 && !sleeps);
    assert(gpio_writes == 3 && last_value == 0);

    reset();
    fail_alarm = true;
    assert(app_blink.entry(2, timed) == EXIT_FAILURE && strstr(output, "no alarm"));

    reset();
    char *invalid[] = {"blink", "0"};
    assert(app_blink.entry(2, invalid) == EXIT_FAILURE && strstr(output, "usage"));
    puts("blink tests passed");
}
