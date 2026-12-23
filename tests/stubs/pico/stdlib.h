#ifndef TEST_PICO_STDLIB_H
#define TEST_PICO_STDLIB_H

#include <stdint.h>

int getchar_timeout_us(uint32_t timeout_us);
void stdio_init_all(void);
void stdio_flush(void);
void sleep_ms(uint32_t ms);

#endif
