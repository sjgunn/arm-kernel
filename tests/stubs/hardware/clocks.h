#ifndef TEST_HARDWARE_CLOCKS_H
#define TEST_HARDWARE_CLOCKS_H

#include <stdint.h>

typedef enum
{
    clk_sys,
    clk_peri,
} clock_handle_t;

uint32_t clock_get_hz(clock_handle_t clock);

#endif
