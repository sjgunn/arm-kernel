cmake_minimum_required(VERSION 3.13)

# Choose the board with -DPICO_BOARD=...
#   pico   Raspberry Pi Pico   (RP2040, Arm Cortex-M0+ cores)
#   pico2  Raspberry Pi Pico 2 (RP2350, Arm Cortex-M33 cores)
set(PICO_BOARD pico CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(multi C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

# The context switch is the one file written separately for each CPU.
if(PICO_RP2040)
    set(SWITCH_SOURCE src/switch_cortex_m0plus.S)
elseif(PICO_RP2350 AND NOT PICO_RISCV)
    set(SWITCH_SOURCE src/switch_cortex_m33.S)
else()
    message(FATAL_ERROR "multi supports the RP2040 and the Arm cores of the RP2350, not ${PICO_PLATFORM}")
endif()

add_executable(multi
    src/main.c
    src/console.c
    src/apps/apps.c
    src/apps/help.c
    src/apps/run.c
    src/apps/attach.c
    src/apps/kill.c
    src/apps/counter.c
    src/apps/top.c
    src/apps/blink.c
    src/apps/blink_hw.c
    src/apps/reboot.c
    src/apps/thread.c
    src/apps/float.c
    src/apps/bench.c
    src/apps/heap.c
    src/apps/dmesg.c
    src/kernel.c
    src/arch_cortex_m.c
    ${SWITCH_SOURCE}
)

if(PICO_RP2350)
    target_sources(multi PRIVATE src/apps/float_hw.S)
endif()

target_compile_options(multi PRIVATE -Wall -Wextra -Wdouble-promotion)

# Let malloc() return NULL when memory runs out, so that the kernel can
# report it to the caller. The pico-sdk's default is to halt the whole system.
target_compile_definitions(multi PRIVATE PICO_MALLOC_PANIC=0)

# Both overclocks are unsupported; the USB PLL is unchanged (48 MHz).
option(MULTI_RP2040_400MHZ "Run the RP2040 at 400 MHz (unsupported)" ON)
set(MULTI_RP2350_CLOCK_MHZ 350 CACHE STRING "RP2350 system clock: 150, 250 or 350 MHz (above 150 unsupported)")
if(PICO_RP2040)
    if(MULTI_RP2040_400MHZ)
        # 12 MHz * 100 / 3 / 1 = 400 MHz. The RP2040 regulator maximum is
        # 1.30 V; this does not guarantee that a particular chip will run.
        target_compile_definitions(multi PRIVATE
            SYS_CLK_HZ=400000000
            PLL_SYS_REFDIV=1
            PLL_SYS_VCO_FREQ_HZ=1200000000
            PLL_SYS_POSTDIV1=3
            PLL_SYS_POSTDIV2=1
            SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST=1
            SYS_CLK_VREG_VOLTAGE_MIN=VREG_VOLTAGE_1_30
            PICO_FLASH_SPI_CLKDIV=8
        )
        # The Pico board defaults to divider 2; at 400 MHz that would put
        # flash at 200 MHz. Keep it at 50 MHz in boot stage 2 as well.
        pico_clone_default_boot_stage2(bs2_400)
        target_compile_definitions(bs2_400 PRIVATE PICO_FLASH_SPI_CLKDIV=8)
        pico_set_boot_stage2(multi bs2_400)
    else()
        target_compile_definitions(multi PRIVATE
            SYS_CLK_HZ=133000000
            PLL_SYS_REFDIV=1
            PLL_SYS_VCO_FREQ_HZ=1596000000
            PLL_SYS_POSTDIV1=6
            PLL_SYS_POSTDIV2=2
        )
    endif()
elseif(PICO_RP2350)
    if (OVERCLOCK)
        target_compile_definitions(multi PRIVATE
            SYS_CLK_HZ=350000000
            PLL_SYS_REFDIV=1
            PLL_SYS_VCO_FREQ_HZ=1050000000
            PLL_SYS_POSTDIV1=3
            PLL_SYS_POSTDIV2=1
            SYS_CLK_VREG_VOLTAGE_AUTO_ADJUST=1
            SYS_CLK_VREG_VOLTAGE_MIN=VREG_VOLTAGE_1_30
            PICO_FLASH_SPI_CLKDIV=7
        )
        
        # Keep flash at 50 MHz in boot stage 2 for either overclock.
        set(RP2350_FLASH_DIV 7)
        set(RP2350_BOOT_STAGE2 bs2_rp2350_${MULTI_RP2350_CLOCK_MHZ})
        pico_clone_default_boot_stage2(${RP2350_BOOT_STAGE2})
        target_compile_definitions(${RP2350_BOOT_STAGE2} PRIVATE PICO_FLASH_SPI_CLKDIV=${RP2350_FLASH_DIV})
        pico_set_boot_stage2(multi ${RP2350_BOOT_STAGE2})
    endif()
endif()

option(MULTI_DEMO "Start the old workload and task-manager monitor" OFF)
if(MULTI_DEMO)
    target_compile_definitions(multi PRIVATE DEMO_RUN=1)
endif()

target_link_libraries(multi
    pico_stdlib
    pico_multicore
    pico_unique_id
    pico_bootrom
    hardware_clocks
    hardware_exception
    hardware_sync
    hardware_timer
    hardware_watchdog
)

# The console uses UART0 (GP0/GP1); USB stdio is optional for later.
set(MULTI_CONSOLE_BAUD 1000000 CACHE STRING "UART console baud rate")
target_compile_definitions(multi PRIVATE PICO_DEFAULT_UART_BAUD_RATE=${MULTI_CONSOLE_BAUD})
option(MULTI_CONSOLE_USB "Also enable USB stdio" OFF)
pico_enable_stdio_usb(multi ${MULTI_CONSOLE_USB})
pico_enable_stdio_uart(multi 1)

# Produce multi.uf2 for drag-and-drop flashing
pico_add_extra_outputs(multi)
