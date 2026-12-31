cmake_minimum_required(VERSION 3.13)

# RP2350 Arm Cortex-M33 only (for example pico2 or pico2_w).
set(PICO_BOARD pico2 CACHE STRING "Board type")
list(APPEND PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src/boards")

include(pico_sdk_import.cmake)

project(rp2350_kernel C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

if(NOT PICO_RP2350 OR PICO_RISCV)
    message(FATAL_ERROR "rp2350_kernel supports only the Arm Cortex-M33 cores of the RP2350, not ${PICO_PLATFORM}")
endif()

add_executable(rp2350_kernel
    src/main.c
    src/kernel.c
    src/arch_cortex_m.c
    src/switch_cortex_m33.S
    src/console.c
    src/process.c
    src/startup.c
    src/vfs/vfs.c
    src/vfs/sd_spi.c
    src/vfs/fat32/fat32.c
    src/apps/system/help.c
    src/apps/system/top.c
    src/apps/system/usbboot.c
    src/apps/system/reboot.c
    src/apps/system/dmesg.c
    src/apps/system/kill.c
    src/apps/system/run.c
    src/apps/system/attach.c
    src/apps/system/shared.c
    src/apps/system/startup.c
    src/apps/system/watch.c
    src/apps/system/ls.c
    src/apps/system/cd.c
    src/apps/system/cat.c
    src/apps/system/touch.c
    src/apps/system/fdisk.c
    src/apps/system/mkdir.c
    src/apps/system/rm.c
    src/apps/drivers/hx711.c
    src/apps/drivers/max31865.c
    src/apps/drivers/cst816d.c
    src/apps/drivers/st7789t3.c
    src/apps/drivers/qmi8658a.c
    src/apps/drivers/mcp3008.c
    src/apps/vfshex.c
    src/apps/testdisk.c
    src/apps/system/mount.c
    src/apps/system/hexdump.c
    src/apps/counter.c
    src/apps/test.c
    src/apps/thread.c
    src/apps/blink.c
)

# Process translation units use static main; the firmware main remains global.
target_compile_options(rp2350_kernel PRIVATE -Wall -Wextra -Wdouble-promotion -Wno-main)
target_include_directories(rp2350_kernel PRIVATE src/vfs)

# Let malloc() return NULL when memory runs out, so that the kernel can
# report it to the caller. The pico-sdk's default is to halt the whole system.
target_compile_definitions(rp2350_kernel PRIVATE PICO_MALLOC_PANIC=0)
# Release builds otherwise write a global lazy formatter pointer from every
# snprintf/vsnprintf call, which is forbidden in unprivileged processes.
target_compile_definitions(rp2350_kernel PRIVATE PICO_PRINTF_ALWAYS_INCLUDED=1)
target_compile_definitions(rp2350_kernel PRIVATE PICO_FLASH_ASSERT_ON_UNSAFE=0)
target_link_options(rp2350_kernel PRIVATE "LINKER:-T${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.ld")
pico_add_link_depend(rp2350_kernel "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime.ld")
set(RP2350_KERNEL_ARENA_SIZE 8192 CACHE STRING "Bytes allocated per process (32-byte multiple, minimum 256)")
if(NOT RP2350_KERNEL_ARENA_SIZE MATCHES "^[0-9]+$")
    message(FATAL_ERROR "RP2350_KERNEL_ARENA_SIZE must be a 32-byte multiple, minimum 256")
endif()
math(EXPR RP2350_KERNEL_ARENA_REMAINDER "${RP2350_KERNEL_ARENA_SIZE} % 32")
if(RP2350_KERNEL_ARENA_SIZE LESS 256 OR NOT RP2350_KERNEL_ARENA_REMAINDER EQUAL 0)
    message(FATAL_ERROR "RP2350_KERNEL_ARENA_SIZE must be a 32-byte multiple, minimum 256")
endif()
target_compile_definitions(rp2350_kernel PRIVATE KERNEL_ARENA_SIZE=${RP2350_KERNEL_ARENA_SIZE})
set(RP2350_KERNEL_SHARED_POOL_SIZE 4096 CACHE STRING "Bytes reserved for the packed shared-value pool (minimum 256)")
if(NOT RP2350_KERNEL_SHARED_POOL_SIZE MATCHES "^[0-9]+$" OR RP2350_KERNEL_SHARED_POOL_SIZE LESS 256)
    message(FATAL_ERROR "RP2350_KERNEL_SHARED_POOL_SIZE must be at least 256 bytes")
endif()
target_compile_definitions(rp2350_kernel PRIVATE SHARED_POOL_SIZE=${RP2350_KERNEL_SHARED_POOL_SIZE})

# Overclocks are unsupported; the USB PLL is unchanged (48 MHz).
set(RP2350_KERNEL_CLOCK_MHZ 350 CACHE STRING "RP2350 system clock: 150, 250 or 350 MHz (above 150 unsupported)")
if(OVERCLOCK)
    target_compile_definitions(rp2350_kernel PRIVATE
        SYS_CLK_HZ=350000000
        PLL_SYS_REFDIV=1
        PLL_SYS_VCO_FREQ_HZ=1050000000
        PLL_SYS_POSTDIV1=3
        PLL_SYS_POSTDIV2=1
        SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST=1
        SYS_CLK_VREG_VOLTAGE_MIN=VREG_VOLTAGE_1_30
        PICO_FLASH_SPI_CLKDIV=7
    )

    set(RP2350_FLASH_DIV 7)
    set(RP2350_BOOT_STAGE2 bs2_rp2350_${RP2350_KERNEL_CLOCK_MHZ})
    pico_clone_default_boot_stage2(${RP2350_BOOT_STAGE2})
    target_compile_definitions(${RP2350_BOOT_STAGE2} PRIVATE PICO_FLASH_SPI_CLKDIV=${RP2350_FLASH_DIV})
    pico_set_boot_stage2(rp2350_kernel ${RP2350_BOOT_STAGE2})
endif()

target_link_libraries(rp2350_kernel
    pico_stdlib
    pico_multicore
    pico_unique_id
    pico_bootrom
    hardware_clocks
    hardware_exception
    hardware_sync
    hardware_timer
    hardware_watchdog
    hardware_flash
    hardware_pio
    hardware_spi
    hardware_i2c
    hardware_pwm
    hardware_dma
    pico_flash
)

# UART and optional USB stdio serve the console and boot diagnostics.
set(RP2350_KERNEL_CONSOLE_BAUD 1000000 CACHE STRING "UART stdio baud rate")
target_compile_definitions(rp2350_kernel PRIVATE PICO_DEFAULT_UART_BAUD_RATE=${RP2350_KERNEL_CONSOLE_BAUD})
option(RP2350_KERNEL_CONSOLE_USB "Also enable USB stdio" ON)
pico_enable_stdio_usb(rp2350_kernel ${RP2350_KERNEL_CONSOLE_USB})
pico_enable_stdio_uart(rp2350_kernel 1)
target_compile_definitions(rp2350_kernel PRIVATE
    USBD_MANUFACTURER=\"PICO\"
    USBD_PRODUCT=\"RP2350\ Kernel\ Console\"
    USBD_DESC_STR_MAX=32
)

# Produce rp2350_kernel.uf2 for drag-and-drop flashing
if(PICO_RP2350_A2_SUPPORTED)
    if(NOT DEFINED PICO_FLASH_SIZE_BYTES)
        message(FATAL_ERROR "rp2350_kernel needs the board flash size to reserve startup and UF2 blocks")
    endif()
    math(EXPR RP2350_KERNEL_FLASH_SIZE "${PICO_FLASH_SIZE_BYTES}")
    if(RP2350_KERNEL_FLASH_SIZE LESS 131072)
        message(FATAL_ERROR "rp2350_kernel needs at least 128 KiB flash to reserve startup and UF2 blocks")
    endif()
    math(EXPR RP2350_KERNEL_FLASH_REMAINDER "${RP2350_KERNEL_FLASH_SIZE} % 65536")
    if(NOT RP2350_KERNEL_FLASH_REMAINDER EQUAL 0)
        message(FATAL_ERROR "rp2350_kernel needs 64 KiB-aligned flash to reserve startup and UF2 blocks")
    endif()
    math(EXPR RP2350_KERNEL_UF2_ABS_BLOCK "0x10000000 + ${RP2350_KERNEL_FLASH_SIZE} - 65536 - 256" OUTPUT_FORMAT HEXADECIMAL)
    set_property(TARGET rp2350_kernel PROPERTY PICOTOOL_EXTRA_UF2_ARGS "--abs-block;${RP2350_KERNEL_UF2_ABS_BLOCK}")
endif()
pico_add_extra_outputs(rp2350_kernel)
