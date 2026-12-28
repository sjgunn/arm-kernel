#ifndef TEST_HARDWARE_PWM_H
#define TEST_HARDWARE_PWM_H

#include <stdint.h>

unsigned pwm_gpio_to_slice_num(unsigned pin);
unsigned pwm_gpio_to_channel(unsigned pin);
void pwm_set_wrap(unsigned slice, uint16_t wrap);
void pwm_set_clkdiv_int_frac(unsigned slice, uint8_t divider, uint8_t fraction);
void pwm_set_chan_level(unsigned slice, unsigned channel, uint16_t level);
void pwm_set_enabled(unsigned slice, bool enabled);

#endif
