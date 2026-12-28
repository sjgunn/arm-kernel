#ifndef TEST_GPIO_H
#define TEST_GPIO_H

#include <stdbool.h>

#define GPIO_OUT true
#define GPIO_IN false
#define NUM_BANK0_GPIOS 30
#define GPIO_FUNC_SPI 1
#define GPIO_FUNC_I2C 3
#define GPIO_FUNC_PWM 4

void gpio_init(unsigned pin);
void gpio_set_dir(unsigned pin, bool out);
void gpio_put(unsigned pin, bool value);
bool gpio_get(unsigned pin);
void gpio_pull_down(unsigned pin);
void gpio_pull_up(unsigned pin);
void gpio_set_function(unsigned pin, unsigned function);

#endif
