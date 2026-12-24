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
    }
}

INSERT AFTER .text;

/* The final sector is reserved for persistent startup configuration. */
ASSERT(__flash_binary_end <= ORIGIN(FLASH) + LENGTH(FLASH) - 4096,
       "firmware overlaps the reserved startup flash sector")
