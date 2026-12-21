#ifndef BLINK_HW_H
#define BLINK_HW_H

#include <stdbool.h>
#include <stdint.h>

bool blink_led_init(void);
void blink_led_set(bool on);
int32_t blink_alarm_schedule(uint32_t period_ms, uint32_t generation);
void blink_alarm_cancel(int32_t id);
int64_t blink_alarm_fired(uint32_t generation);

#endif
