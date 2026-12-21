#ifndef TEST_PICO_STDLIB_H
#define TEST_PICO_STDLIB_H

#include <stdint.h>

int getchar_timeout_us(uint32_t timeout_us);
void stdio_init_all(void);

#endif
