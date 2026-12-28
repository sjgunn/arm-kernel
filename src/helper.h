#ifndef APP_HELPER_H
#define APP_HELPER_H

#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include "kernel.h"

#ifdef PICO_ON_DEVICE
#include "pico.h"
#endif

static inline void fit_text(char *out, size_t size, const char *text)
{
    if (size < 4)
    {
        if (size)
        {
            out[0] = '\0';
        }

        return;
    }

    size_t length = strlen(text);
    if (length < size)
    {
        memcpy(out, text, length + 1);
    }

    else
    {
        memcpy(out, text, size - 4);
        memcpy(out + size - 4, "...", 4);
    }
}

static inline uint64_t wait_us_cycles(uint32_t microseconds)
{
    return (uint64_t)microseconds * kernel_clock_hz() / 1000000;
}

static inline void wait_us(uint32_t microseconds)
{
#ifdef PICO_ON_DEVICE
    uint64_t cycles = wait_us_cycles(microseconds);
    while (cycles > UINT32_MAX)
    {
        busy_wait_at_least_cycles(UINT32_MAX);
        cycles -= UINT32_MAX;
    }

    if (cycles)
    {
        busy_wait_at_least_cycles((uint32_t)cycles);
    }
#else
    // Host builds can evaluate the conversion but do not provide Pico cycle timing.
    (void)microseconds;
#endif
}

static inline const char *flash_manufacturer_name(uint8_t id)
{
    switch (id)
    {
    case 0xEF:
        return "Winbond";

    case 0xC2:
        return "Macronix";

    case 0x20:
        return "Micron/ST";

    case 0x1F:
        return "Adesto/Atmel";

    case 0x9D:
        return "ISSI";

    case 0xBF:
        return "SST";

    case 0x01:
        return "Spansion/Cypress";

    case 0xC8:
        return "GigaDevice";

    case 0x85:
        return "Puya";

    case 0x68:
        return "Boya";

    default:
        return "Unknown";
    }
}

static inline const char *flash_memory_type_name(uint8_t manufacturer, uint8_t type)
{
    switch (manufacturer)
    {
    case 0xEF: // Winbond
        switch (type)
        {
        case 0x40:
            return "W25Q";

        case 0x60:
            return "W25Q (extended)";

        default:
            return "Unknown Winbond";
        }

    case 0xC2: // Macronix
        switch (type)
        {
        case 0x20:
            return "MX25L";

        default:
            return "Unknown Macronix";
        }

    case 0xC8: // GigaDevice
        switch (type)
        {
        case 0x40:
            return "GD25Q";

        case 0x60:
            return "GD25LQ";

        default:
            return "Unknown GigaDevice";
        }

    default:
        return "Unknown";
    }
}
#endif
