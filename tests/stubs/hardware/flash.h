#ifndef TEST_HARDWARE_FLASH_H
#define TEST_HARDWARE_FLASH_H

#include <stddef.h>
#include <stdint.h>

void flash_do_cmd(const uint8_t *tx, uint8_t *rx, size_t length);

#endif
