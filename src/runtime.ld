/* Pico's default script puts libgcc/libm and some libc helpers in RAM.
   Keep their code and constants in executable flash for unprivileged processes. */
SECTIONS
{
    .runtime_text :
    {
        *libgcc.a:(.text* .rodata*)
        *libm.a:(.text* .rodata*)
        *libc.a:*lib_a-mem*.o(.text* .rodata*)
    }
}

INSERT AFTER .text;

ASSERT(__flash_binary_end <= ORIGIN(FLASH) + LENGTH(FLASH) - 8192,
       "firmware overlaps the reserved startup flash sectors")
