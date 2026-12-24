#ifndef TEST_GPIO_H
#define TEST_GPIO_H

#include <stdbool.h>

#define GPIO_OUT true

void gpio_init(unsigned pin);
void gpio_set_dir(unsigned pin, bool out);
void gpio_put(unsigned pin, bool value);

#endif
