#ifndef TEST_HARDWARE_SPI_H
#define TEST_HARDWARE_SPI_H

#include <stddef.h>
#include <stdint.h>

typedef struct spi_inst spi_inst_t;
extern spi_inst_t *spi0;
extern spi_inst_t *spi1;

#define SPI_CPOL_0 0
#define SPI_CPHA_0 0
#define SPI_CPHA_1 1
#define SPI_MSB_FIRST 0

void spi_set_format(spi_inst_t *spi, unsigned bits, unsigned cpol, unsigned cpha, unsigned order);
int spi_write_read_blocking(spi_inst_t *spi, const uint8_t *src, uint8_t *dst, size_t len);
int spi_write_blocking(spi_inst_t *spi, const uint8_t *src, size_t len);
int spi_write16_blocking(spi_inst_t *spi, const uint16_t *src, size_t len);
bool spi_is_busy(spi_inst_t *spi);

#endif
