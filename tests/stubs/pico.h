#ifndef TEST_PICO_H
#define TEST_PICO_H

#include <stdio.h>
#include <stdlib.h>

#define panic(...)                    \
    do                                \
    {                                 \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n");        \
        abort();                      \
    } while (0)

#endif
