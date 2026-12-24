/* Pico's default script puts libgcc/libm and some libc helpers in RAM.
   Keep their code and constants in executable flash for unprivileged processes. */
SECTIONS
{
    .runtime_text :
    {
        /* Compiler runtime helpers remain executable by unprivileged processes. */
        *libgcc.a:(.text* .rodata*)
        *libm.a:(.text* .rodata*)
        *libc.a:*lib_a-mem*.o(.text* .rodata*)
        /* SDK SPI transfers are RAM-only by default; processes need them in executable flash. */
        *spi.c.o(.time_critical.spi_*)
    }
}

INSERT AFTER .text;

ASSERT(spi_write_blocking >= ORIGIN(FLASH) && spi_write_blocking < __flash_binary_end,
       "SPI write code must be executable from flash")
ASSERT(spi_write_read_blocking >= ORIGIN(FLASH) && spi_write_read_blocking < __flash_binary_end,
       "SPI transfer code must be executable from flash")

/* Keep the startup and UF2 workaround in separate 64 KiB flash blocks. */
ASSERT(__flash_binary_end <= ORIGIN(FLASH) + LENGTH(FLASH) - 131072,
       "firmware overlaps the reserved startup or UF2 flash blocks")
