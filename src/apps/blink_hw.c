#include "blink_hw.h"

#include "pico/stdlib.h"

bool blink_led_init(void)
{
#ifdef PICO_DEFAULT_LED_PIN
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    return true;
#else
    return false;
#endif
}

void blink_led_set(bool on)
{
#ifdef PICO_DEFAULT_LED_PIN
    gpio_put(PICO_DEFAULT_LED_PIN, on);
#else
    (void)on;
#endif
}

static int64_t alarm_callback(alarm_id_t id, void *data)
{
    (void)id;
    return blink_alarm_fired((uint32_t)(uintptr_t)data);
}

int32_t blink_alarm_schedule(uint32_t period_ms, uint32_t generation)
{
    return add_alarm_in_ms(period_ms, alarm_callback, (void *)(uintptr_t)generation, true);
}

void blink_alarm_cancel(int32_t id)
{
    if (id > 0)
    {
        cancel_alarm(id);
    }
}
