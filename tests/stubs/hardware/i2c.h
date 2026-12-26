#ifndef TEST_HARDWARE_I2C_H
#define TEST_HARDWARE_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct i2c_hw i2c_hw_t;
typedef struct i2c_inst
{
    i2c_hw_t *hw;
    bool restart_on_next;
} i2c_inst_t;

extern i2c_hw_t *i2c0_hw;
extern i2c_hw_t *i2c1_hw;

int i2c_write_blocking(i2c_inst_t *i2c, uint8_t address, const uint8_t *data, size_t length, bool nostop);
int i2c_read_blocking(i2c_inst_t *i2c, uint8_t address, uint8_t *data, size_t length, bool nostop);

#endif
