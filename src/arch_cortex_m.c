// CPU-specific half of the kernel for the RP2350 Cortex-M33.

#include "arch.h"
#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/exception.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/structs/io_bank0.h"
#include "hardware/pio.h"
#include "hardware/spi.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/sio.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/watchdog.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "kernel.h"
#include "pico.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/time.h"
#include "pico/unique_id.h"

#define EXC_RETURN_THREAD_PSP 0xfffffffdu // Exception return to Thread mode on PSP without FP state.
#define XPSR_THUMB 0x01000000u // Thumb-state bit in a fresh exception frame.
#define ICSR_PENDSVSET (1u << 28) // request the PendSV exception
#define SYSTICK_ENABLE (1u << 0) // start counting
#define SYSTICK_TICKINT (1u << 1) // raise the SysTick exception at zero
#define SYSTICK_CLKSOURCE (1u << 2) // count system clock cycles
#define SYSTICK_MAX_RELOAD 0x00ffffffu // Maximum 24-bit SysTick reload value.
#define CONTROL_NPRIV (1u << 0) // CONTROL bit that selects unprivileged Thread mode.
#define CFSR_MMARVALID (1u << 7) // CFSR bit indicating a valid MemManage fault address.
#define MPU_FLASH_REGION 0 // MPU region for executable flash.
#define MPU_STACK_REGION 1 // MPU region for the current process stack.
#define MPU_HEAP_REGION 2 // MPU region for the current process heap.
#define MPU_SHARED_REGION 3 // MPU region for fixed shared RAM.
#define MPU_IO_REGION 4 // MPU region for GPIO IO bank and aliases.
#define MPU_FIXED_SHARED_REGION 5 // MPU region for fixed shared RAM; pad registers remain privileged.
#define MPU_SIO_GPIO_REGION 6 // MPU region for SIO GPIO registers.
#define MPU_PERIPHERAL_REGION 7 // MPU region for SPI, I2C, ADC and PWM register blocks.
#define MPU_GPIO_BANK_SIZE 0x4000 // GPIO bank size including atomic aliases.
#define MPU_SIO_GPIO_SIZE 0x40 // GPIO-only SIO span; FIFO and spinlocks are excluded.
#define MPU_PERIPHERAL_SIZE (TIMER0_BASE - SPI0_BASE) // Ends before the privileged timers.
#define MPU_REG(offset) (*(volatile uint32_t *)(PPB_BASE + (offset))) // Access an MPU register in the private peripheral bus.
#define MPU_RW (1u << M33_MPU_RBAR_AP_LSB) // Read/write MPU access encoding.
#define MPU_RO (3u << M33_MPU_RBAR_AP_LSB) // Read-only MPU access encoding.
#define MPU_INNER_SHAREABLE (3u << M33_MPU_RBAR_SH_LSB) // Inner-shareable MPU encoding.
#define MPU_DEVICE_ATTRIBUTE (1u << M33_MPU_RLAR_ATTRINDX_LSB) // Device memory attribute index in RLAR.
#define KERNEL_SPIN_LOCK spin_lock_instance(PICO_SPINLOCK_ID_OS1) // SDK spinlock reserved for kernel scheduler state.
#define HEAP_SPIN_LOCK spin_lock_instance(PICO_SPINLOCK_ID_OS2) // SDK spinlock reserved for allocator bookkeeping.

/**
 * @brief Cortex-M33 exception frame saved by PendSV and the CPU.
 */
struct frame
{
    uint32_t r4; // Saved general-purpose register r4.
    uint32_t r5; // Saved general-purpose register r5.
    uint32_t r6; // Saved general-purpose register r6.
    uint32_t r7; // Saved general-purpose register r7.
    uint32_t r8; // Saved general-purpose register r8.
    uint32_t r9; // Saved general-purpose register r9.
    uint32_t r10; // Saved general-purpose register r10.
    uint32_t r11; // Saved general-purpose register r11.
    uint32_t exc_return; // Exc return.
    uint32_t r0; // Automatically stacked register r0.
    uint32_t r1; // Automatically stacked register r1.
    uint32_t r2; // Automatically stacked register r2.
    uint32_t r3; // Automatically stacked register r3.
    uint32_t r12; // Automatically stacked register r12.
    uint32_t lr; // Automatically stacked link register.
    uint32_t pc; // Automatically stacked program counter.
    uint32_t xpsr; // Automatically stacked program status register.
};

/**
 * @brief Kernel tracking for one SDK-claimed PIO state machine.
 */
struct pio_resource
{
    PIO pio; // SDK PIO block.
    unsigned sm; // State-machine index within the block.
    int offset; // Loaded program offset.
    pio_program_t program; // Program descriptor retained until removal.
    unsigned set_pin; // GPIO to release when closing.
    bool active; // Whether this state machine is currently owned.
};

static struct pio_resource pio_resources[KERNEL_MAX_PIO]; // SDK state machines in hardware handle order.
static bool spi_initialized[2]; // Whether each SPI bus was initialized by the kernel.
static bool i2c_initialized[2]; // Whether each I2C bus was initialized by the kernel.
static int spi_dma_channel[2] = {-1, -1};

_Static_assert(SIO_GPIO_HI_OE_SET_OFFSET + 4 <= MPU_SIO_GPIO_SIZE, "GPIO output-enable registers must be mapped");
_Static_assert(SIO_FIFO_ST_OFFSET >= MPU_SIO_GPIO_SIZE, "SIO FIFO must remain privileged");
_Static_assert(SIO_SPINLOCK_ST_OFFSET >= MPU_SIO_GPIO_SIZE, "SIO spinlocks must remain privileged");
_Static_assert(REG_ALIAS_CLR_BITS + 0x100 <= MPU_GPIO_BANK_SIZE, "GPIO atomic aliases must be mapped");
_Static_assert(KERNEL_PWM_SLICES == NUM_PWM_SLICES, "PWM bus locks must cover all RP2350 slices");
_Static_assert(SPI0_BASE < SPI1_BASE && SPI1_BASE < I2C0_BASE && I2C0_BASE < I2C1_BASE &&
               I2C1_BASE < ADC_BASE && ADC_BASE < PWM_BASE && PWM_BASE + 0x8000 == TIMER0_BASE,
               "peripheral MPU region must include SPI, I2C, ADC and PWM but exclude timers");

/**
 * @brief Alarm callback.
 * @param id Object or scheduler identifier.
 * @param arg Opaque entry argument.
 * @returns Negative microsecond delay to repeat, or zero to stop.
 */
static int64_t alarm_callback(alarm_id_t id, void *arg);
static void gpio_irq_callback(uint gpio, uint32_t events);
static void dma_irq_callback(void);
static void mpu_init(void);
static uint32_t fault_pc(const uint32_t *frame);
static uint32_t fault_address(uint32_t cfsr);
static void start_tick(void);
static void fpu_init(void);
static bool spi_baudrate_valid(uint32_t baudrate);

/**
 * @brief Alarm callback.
 * @param id Object or scheduler identifier.
 * @param arg Opaque entry argument.
 * @returns Negative microsecond delay to repeat, or zero to stop.
 */
static int64_t alarm_callback(alarm_id_t id, void *arg)
{
    (void)id;
    return kernel_alarm_fired((uint32_t)(uintptr_t)arg);
}

/**
 * @brief Forward GPIO edge events to the kernel without running process code in IRQ context.
 * @param gpio GPIO number.
 * @param events Edge event mask.
 * @returns None.
 */
static void gpio_irq_callback(uint gpio, uint32_t events)
{
    kernel_gpio_irq_fired(gpio, events);
}

static void dma_irq_callback(void)
{
    for (unsigned bus = 0; bus < 2; bus++)
    {
        int channel = spi_dma_channel[bus];
        if (channel >= 0 && dma_channel_get_irq0_status(channel))
        {
            dma_channel_acknowledge_irq0(channel);
            kernel_spi_dma_fired(bus);
        }
    }
}

/**
 * @brief Validate a baud rate before calling the SDK's asserting SPI divider logic.
 * @param baudrate Requested frequency in Hz.
 * @returns True when the SDK can represent the requested baud rate.
 */
static bool spi_baudrate_valid(uint32_t baudrate)
{
    uint32_t clock = clock_get_hz(clk_peri);
    return baudrate && baudrate <= clock / 2 && baudrate >= (clock + 254u * 256u - 1) / (254u * 256u);
}

/**
 * @brief Map an RP2350 PIO index to its SDK block.
 * @param index PIO block index.
 * @returns Corresponding SDK PIO block.
 */
static PIO pio_instance(unsigned index)
{
    return index == 0 ? pio0 : index == 1 ? pio1 : pio2;
}

/**
 * @brief Claim and start a PIO state machine using the Pico SDK.
 * @param config Flash-resident program and state-machine configuration.
 * @returns Nonzero hardware handle, or zero when unavailable.
 */
uint32_t arch_pio_open(const struct kernel_pio_config *config)
{
    if (!config || !config->instructions || !config->length || config->length > 32 ||
        config->origin < -1 || config->origin >= 32 || config->set_pin >= NUM_BANK0_GPIOS ||
        config->in_pin >= NUM_BANK0_GPIOS || config->set_pin == config->in_pin ||
        !config->push_threshold || config->push_threshold > 32 || config->initial_x > 31 || !config->clock_div)
    {
        return 0;
    }

    for (unsigned index = 0; index < NUM_PIOS; index++)
    {
        PIO pio = pio_instance(index);
#if PICO_PIO_USE_GPIO_BASE
        unsigned base = pio_get_gpio_base(pio);
        if (config->set_pin < 16 || config->in_pin < 16)
        {
            if (base || config->set_pin >= 32 || config->in_pin >= 32)
            {
                continue;
            }
        }

        else if (config->set_pin >= 32 || config->in_pin >= 32)
        {
            if (!base)
            {
                if (pio_sm_is_claimed(pio, 0) || pio_sm_is_claimed(pio, 1) ||
                    pio_sm_is_claimed(pio, 2) || pio_sm_is_claimed(pio, 3))
                {
                    continue;
                }

                if (pio_set_gpio_base(pio, 16) != PICO_OK)
                {
                    continue;
                }
            }
        }
#endif
        int sm = pio_claim_unused_sm(pio, false);
        if (sm < 0)
        {
            continue;
        }

        struct pio_resource *resource = &pio_resources[index * KERNEL_PIO_STATE_MACHINES + sm];
        resource->program = (pio_program_t){
            .instructions = config->instructions,
            .length = config->length,
            .origin = config->origin,
            .pio_version = 0,
        };
        int offset = pio_add_program(pio, &resource->program);
        if (offset < 0)
        {
            pio_sm_unclaim(pio, sm);
            continue;
        }

        pio_sm_config sm_config = pio_get_default_sm_config();
        sm_config_set_set_pins(&sm_config, config->set_pin, 1);
        sm_config_set_in_pins(&sm_config, config->in_pin);
        sm_config_set_in_shift(&sm_config, config->shift_right, config->autopush, config->push_threshold);
        sm_config_set_fifo_join(&sm_config, PIO_FIFO_JOIN_RX);
        sm_config_set_clkdiv_int_frac(&sm_config, config->clock_div, 0);
        if (pio_sm_init(pio, sm, offset, &sm_config) != PICO_OK)
        {
            pio_remove_program(pio, &resource->program, offset);
            pio_sm_unclaim(pio, sm);
            continue;
        }

        if (pio_sm_set_consecutive_pindirs(pio, sm, config->set_pin, 1, true) != PICO_OK)
        {
            pio_remove_program(pio, &resource->program, offset);
            pio_sm_unclaim(pio, sm);
            continue;
        }

        pio_sm_set_pins_with_mask64(pio, sm, 0, 1ull << config->set_pin);
        pio_gpio_init(pio, config->set_pin);
        pio_sm_exec_wait_blocking(pio, sm, pio_encode_set(pio_x, config->initial_x));
        resource->pio = pio;
        resource->sm = sm;
        resource->offset = offset;
        resource->set_pin = config->set_pin;
        resource->active = true;
        pio_sm_set_enabled(pio, sm, true);
        return index * KERNEL_PIO_STATE_MACHINES + sm + 1;
    }

    return 0;
}

/**
 * @brief Read a PIO FIFO word without blocking.
 * @param handle Hardware handle.
 * @param value Destination for the FIFO word.
 * @returns True when a word was read, false if empty or invalid.
 */
bool arch_pio_read(uint32_t handle, uint32_t *value)
{
    if (!handle || handle > KERNEL_MAX_PIO || !value)
    {
        return false;
    }

    struct pio_resource *resource = &pio_resources[handle - 1];
    if (!resource->active || pio_sm_is_rx_fifo_empty(resource->pio, resource->sm))
    {
        return false;
    }

    *value = pio_sm_get(resource->pio, resource->sm);
    return true;
}

/**
 * @brief Stop and release a PIO state machine and its program.
 * @param handle Hardware handle.
 * @returns True when released, false if invalid or already closed.
 */
bool arch_pio_close(uint32_t handle)
{
    if (!handle || handle > KERNEL_MAX_PIO)
    {
        return false;
    }

    struct pio_resource *resource = &pio_resources[handle - 1];
    if (!resource->active)
    {
        return false;
    }

    pio_sm_set_enabled(resource->pio, resource->sm, false);
    pio_sm_set_pins_with_mask64(resource->pio, resource->sm, 0, 1ull << resource->set_pin);
    gpio_init(resource->set_pin);
    pio_remove_program(resource->pio, &resource->program, resource->offset);
    pio_sm_unclaim(resource->pio, resource->sm);
    resource->active = false;
    return true;
}

/**
 * @brief Initialize an SPI bus or change its baud without resetting an initialized bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t arch_spi_init(unsigned bus, uint32_t baudrate)
{
    if (bus > 1 || !spi_baudrate_valid(baudrate))
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    spi_inst_t *spi = bus == 0 ? spi0 : spi1;
    uint32_t actual = spi_initialized[bus] ? spi_set_baudrate(spi, baudrate) : spi_init(spi, baudrate);
    spi_initialized[bus] = true;
    arch_unlock(lock);
    return actual;
}

/**
 * @brief Disable and reset an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns True when deinitialized, false if invalid or not initialized.
 */
bool arch_spi_deinit(unsigned bus)
{
    if (bus > 1)
    {
        return false;
    }

    uint32_t lock = arch_lock();
    bool initialized = spi_initialized[bus];
    if (initialized)
    {
        spi_deinit(bus == 0 ? spi0 : spi1);
        spi_initialized[bus] = false;
    }

    arch_unlock(lock);
    return initialized;
}

/**
 * @brief Set the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t arch_spi_set_baudrate(unsigned bus, uint32_t baudrate)
{
    if (bus > 1 || !spi_baudrate_valid(baudrate))
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    uint32_t actual = spi_initialized[bus] ? spi_set_baudrate(bus == 0 ? spi0 : spi1, baudrate) : 0;
    arch_unlock(lock);
    return actual;
}

/**
 * @brief Get the baud rate of an initialized SPI bus.
 * @param bus SPI bus index (0 or 1).
 * @returns Actual baud rate, or zero when invalid or uninitialized.
 */
uint32_t arch_spi_get_baudrate(unsigned bus)
{
    if (bus > 1)
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    uint32_t actual = spi_initialized[bus] ? spi_get_baudrate(bus == 0 ? spi0 : spi1) : 0;
    arch_unlock(lock);
    return actual;
}

bool arch_spi_dma_open(unsigned bus)
{
    if (bus >= 2 || spi_dma_channel[bus] >= 0)
    {
        return false;
    }

    int channel = dma_claim_unused_channel(false);
    if (channel < 0)
    {
        return false;
    }

    spi_dma_channel[bus] = channel;
    dma_channel_acknowledge_irq0(channel);
    dma_channel_set_irq0_enabled(channel, true);
    return true;
}

bool arch_spi_dma_start(unsigned bus, const uint16_t *data, size_t pixels)
{
    if (bus >= 2 || spi_dma_channel[bus] < 0 || !spi_initialized[bus] || !data || (uintptr_t)data % 2 ||
        !pixels || pixels > 0x0fffffffu)
    {
        return false;
    }

    spi_inst_t *spi = bus == 0 ? spi0 : spi1;
    int channel = spi_dma_channel[bus];
    if (spi_is_busy(spi) || dma_channel_is_busy(channel))
    {
        return false;
    }

    spi_set_format(spi, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    dma_channel_config config = dma_channel_get_default_config(channel);
    channel_config_set_transfer_data_size(&config, DMA_SIZE_16);
    channel_config_set_read_increment(&config, true);
    channel_config_set_write_increment(&config, false);
    channel_config_set_dreq(&config, spi_get_dreq(spi, true));
    dma_channel_configure(channel, &config, &spi_get_hw(spi)->dr, data, dma_encode_transfer_count(pixels), true);
    return true;
}

void arch_spi_dma_close(unsigned bus)
{
    if (bus >= 2 || spi_dma_channel[bus] < 0)
    {
        return;
    }

    int channel = spi_dma_channel[bus];
    dma_channel_set_irq0_enabled(channel, false);
    dma_channel_abort(channel);
    dma_channel_acknowledge_irq0(channel);
    dma_channel_unclaim(channel);
    spi_dma_channel[bus] = -1;
}

/**
 * @brief Initialize an I2C bus, or change its baud without resetting an initialized bus.
 * @param bus I2C bus index (0 or 1).
 * @param baudrate Requested frequency in Hz.
 * @returns Actual baud rate, or zero when invalid.
 */
uint32_t arch_i2c_init(unsigned bus, uint32_t baudrate)
{
    if (bus > 1 || baudrate < 10000 || baudrate > 1000000)
    {
        return 0;
    }

    uint32_t clock = clock_get_hz(clk_sys);
    uint32_t period = (clock + baudrate / 2) / baudrate;
    uint32_t low = period * 3 / 5;
    uint32_t high = period - low;
    if (high < 8 || low < 8 || high > 0xffff || low > 0xffff)
    {
        return 0;
    }

    uint32_t lock = arch_lock();
    i2c_inst_t *i2c = bus == 0 ? i2c0 : i2c1;
    uint32_t actual = i2c_initialized[bus] ? i2c_set_baudrate(i2c, baudrate) : i2c_init(i2c, baudrate);
    i2c_initialized[bus] = true;
    arch_unlock(lock);
    return actual;
}

/**
 * @brief Enable a GPIO edge interrupt on core zero.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns True when enabled.
 */
bool arch_gpio_irq_open(unsigned pin, uint32_t events)
{
    if (pin >= NUM_BANK0_GPIOS)
    {
        return false;
    }

    gpio_acknowledge_irq(pin, events);
    hw_set_bits(&io_bank0_hw->proc0_irq_ctrl.inte[pin / 8], events << (4 * (pin % 8)));
    return true;
}

/**
 * @brief Disable a GPIO edge interrupt on core zero.
 * @param pin GPIO number.
 * @param events Edge event mask.
 * @returns None.
 */
void arch_gpio_irq_close(unsigned pin, uint32_t events)
{
    if (pin < NUM_BANK0_GPIOS)
    {
        hw_clear_bits(&io_bank0_hw->proc0_irq_ctrl.inte[pin / 8], events << (4 * (pin % 8)));
        gpio_acknowledge_irq(pin, events);
    }
}

/**
 * @brief Program an MPU region with normal or device memory attributes.
 * @param region Region supplied by the caller.
 * @param base Base supplied by the caller.
 * @param size Size in bytes.
 * @param writable Writable supplied by the caller.
 * @param device Device supplied by the caller.
 * @returns None.
 */
static void mpu_region(unsigned region, uintptr_t base, size_t size, bool writable, bool device)
{
    MPU_REG(M33_MPU_RNR_OFFSET) = region;
    MPU_REG(M33_MPU_RLAR_OFFSET) = 0;
    if (size)
    {
        hard_assert(base % 32 == 0 && size % 32 == 0 && size >= 32);
        MPU_REG(M33_MPU_RBAR_OFFSET) = base | MPU_INNER_SHAREABLE | (writable ? MPU_RW : MPU_RO) | (writable ? M33_MPU_RBAR_XN_BITS : 0);
        MPU_REG(M33_MPU_RLAR_OFFSET) = ((base + size - 1) & M33_MPU_RLAR_LIMIT_BITS) | (device ? MPU_DEVICE_ATTRIBUTE : 0) | M33_MPU_RLAR_EN_BITS;
    }
}

/**
 * @brief Initialize MPU regions, including GPIO banks and their atomic aliases.
 * @returns None.
 */
static void mpu_init(void)
{
    hard_assert((MPU_REG(M33_MPU_TYPE_OFFSET) & M33_MPU_TYPE_DREGION_BITS) >> M33_MPU_TYPE_DREGION_LSB == 8);
    MPU_REG(M33_MPU_CTRL_OFFSET) = 0;
    for (unsigned i = 0; i < 8; i++)
    {
        mpu_region(i, 0, 0, false, false);
    }

    MPU_REG(M33_MPU_MAIR0_OFFSET) = 0x44; // 0: normal, non-cacheable; 1: Device-nGnRnE
    mpu_region(MPU_FLASH_REGION, XIP_BASE, PICO_FLASH_SIZE_BYTES, false, false);
    size_t shared_size;
    void *shared = kernel_shared_region(&shared_size);
    mpu_region(MPU_FIXED_SHARED_REGION, (uintptr_t)shared, shared_size, true, false);
    mpu_region(MPU_IO_REGION, IO_BANK0_BASE, MPU_GPIO_BANK_SIZE, true, true);
    // GPIO input/output registers; the FIFO and spinlocks remain privileged.
    mpu_region(MPU_SIO_GPIO_REGION, SIO_BASE, MPU_SIO_GPIO_SIZE, true, true);
    mpu_region(MPU_PERIPHERAL_REGION, SPI0_BASE, MPU_PERIPHERAL_SIZE, true, true);
    MPU_REG(M33_MPU_CTRL_OFFSET) = M33_MPU_CTRL_PRIVDEFENA_BITS | M33_MPU_CTRL_ENABLE_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
}

bool arch_gpio_pulls(unsigned pin, bool up, bool down)
{
    if (pin >= NUM_BANK0_GPIOS)
    {
        return false;
    }

    gpio_set_pulls(pin, up, down);
    return true;
}

bool arch_gpio_config(unsigned pin, unsigned function, bool init)
{
    if (pin >= NUM_BANK0_GPIOS || (!init && function > GPIO_FUNC_NULL))
    {
        return false;
    }

    if (init)
    {
        gpio_init(pin);
    }

    else
    {
        gpio_set_function(pin, (gpio_function_t)function);
    }

    return true;
}

/**
 * @brief Fault pc.
 * @param frame Frame supplied by the caller.
 * @returns Faulting program counter, or zero when the frame is invalid.
 */
static uint32_t fault_pc(const uint32_t *frame)
{
    uintptr_t address = (uintptr_t)frame;
    if (address % 4 || address < SRAM_BASE || address > SRAM_END - 8 * sizeof(uint32_t))
    {
        return 0;
    }

    return frame[6];
}

/**
 * @brief Fault address.
 * @param cfsr Configurable Fault Status Register value.
 * @returns Fault address, or zero when the CFSR has no valid address.
 */
static uint32_t fault_address(uint32_t cfsr)
{
    if (cfsr & CFSR_MMARVALID)
    {
        return scb_hw->mmfar;
    }

    if (cfsr & M33_CFSR_BFSR_BFARVALID_BITS)
    {
        return scb_hw->bfar;
    }

    return 0;
}

/**
 * @brief Start tick.
 * @returns None.
 */
static void start_tick(void)
{
    uint32_t reload = clock_get_hz(clk_sys) / 1000 * KERNEL_TICK_MS - 1;
    hard_assert(reload <= SYSTICK_MAX_RELOAD);

    systick_hw->rvr = reload;
    systick_hw->cvr = 0;
    systick_hw->csr = SYSTICK_CLKSOURCE | SYSTICK_TICKINT | SYSTICK_ENABLE;
}

/**
 * @brief Enable unprivileged GPIO and floating-point coprocessor access and eager FP saving.
 * @returns None.
 */
static void fpu_init(void)
{
    scb_hw->cpacr |= M33_CPACR_CP0_BITS | M33_CPACR_CP10_BITS | M33_CPACR_CP11_BITS;
    volatile uint32_t *fpccr = (volatile uint32_t *)(PPB_BASE + M33_FPCCR_OFFSET);
    // PendSV restores FP registers itself; deferred saving could fault there.
    *fpccr = (*fpccr & ~(M33_FPCCR_LSPEN_BITS | M33_FPCCR_LSPACT_BITS)) | M33_FPCCR_ASPEN_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
}

/**
 * @brief Schedule a Pico SDK hardware alarm and pass its token to the callback.
 * @param period_ms Repeating period in milliseconds.
 * @param token Unique token passed to the hardware callback.
 * @returns Hardware alarm ID, or a negative value if unavailable.
 */
int32_t arch_alarm_schedule(uint32_t period_ms, uint32_t token)
{
    return add_alarm_in_ms(period_ms, alarm_callback, (void *)(uintptr_t)token, true);
}

/**
 * @brief Cancel a Pico SDK alarm if it was successfully scheduled.
 * @param id Object or scheduler identifier.
 * @returns None.
 */
void arch_alarm_cancel(int32_t id)
{
    if (id >= 0)
    {
        cancel_alarm(id);
    }
}

/**
 * @brief Program the process stack and heap MPU regions on this core.
 * @param stack Stack base address.
 * @param stack_size Stack size in bytes.
 * @param heap Heap base address or heap snapshot.
 * @param heap_size Heap size in bytes.
 * @returns None.
 */
void arch_set_process_memory(uintptr_t stack, size_t stack_size, uintptr_t heap, size_t heap_size)
{
    mpu_region(MPU_STACK_REGION, stack, stack_size, true, false);
    mpu_region(MPU_HEAP_REGION, heap, heap_size, true, false);
    __asm volatile("dsb\n isb" : : : "memory");
}

/**
 * @brief Check whether an address range is wholly within executable flash.
 * @param address Fault address when available.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_flash_contains(uintptr_t address, size_t size)
{
    return address >= XIP_BASE && address - XIP_BASE <= PICO_FLASH_SIZE_BYTES &&
           size <= PICO_FLASH_SIZE_BYTES - (address - XIP_BASE);
}

/**
 * @brief Reset into BOOTSEL USB drive mode.
 * @returns None.
 */
void arch_usbboot(void)
{
    reset_usb_boot(0, 0);
    panic("usbboot returned");
}

/**
 * @brief Initialize a stack frame for a new execution context.
 * @param stack_top Top of the initial stack.
 * @param entry Entry function.
 * @param arg Entry argument.
 * @returns Saved stack pointer for the initial context switch.
 */
void *arch_init_stack(void *stack_top, void (*entry)(void *), void *arg)
{
    // The CPU requires the stack to be 8-byte aligned above its part of the frame.
    struct frame *f = (struct frame *)((uintptr_t)stack_top & ~(uintptr_t)7) - 1;

    *f = (struct frame){
        .exc_return = EXC_RETURN_THREAD_PSP,
        .r0 = (uint32_t)arg, // first argument of entry()
        .lr = (uint32_t)process_exit, // where entry() returns to
        .pc = (uint32_t)entry & ~1u, // where execution begins
        .xpsr = XPSR_THUMB,
    };

    return f;
}

/**
 * @brief Check whether a saved stack pointer is below its limit.
 * @param sp Sp supplied by the caller.
 * @param stack_limit Stack limit supplied by the caller.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_sp_is_below(const void *sp, const void *stack_limit)
{
    return (uintptr_t)sp < (uintptr_t)stack_limit;
}

/**
 * @brief Request PendSV on the calling core.
 * @returns None.
 */
void arch_pend_switch(void)
{
    scb_hw->icsr = ICSR_PENDSVSET;
    // Make sure the exception is taken before the next instruction runs
    __asm volatile("dsb\n isb");
}

/**
 * @brief Return whether execution is privileged or in an exception.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool arch_privileged(void)
{
    uint32_t ipsr; // Ipsr.
    uint32_t control; // Control.
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    __asm volatile("mrs %0, control" : "=r"(control));
    return ipsr || !(control & CONTROL_NPRIV);
}

/**
 * @brief Set Thread-mode privilege for the incoming scheduler context.
 * @param privileged Privileged supplied by the caller.
 * @returns None.
 */
void arch_set_privilege(bool privileged)
{
    uint32_t control;
    __asm volatile("mrs %0, control" : "=r"(control));
    if (privileged)
    {
        control &= ~CONTROL_NPRIV;
    }

    else
    {
        control |= CONTROL_NPRIV;
    }

    __asm volatile("msr control, %0\n isb" : : "r"(control) : "memory");
}

/**
 * @brief Issue SVC and return the value written by the kernel.
 * @param number Number supplied by the caller.
 * @param a A supplied by the caller.
 * @param b B supplied by the caller.
 * @param c C supplied by the caller.
 * @returns Value written to r0 by the SVC handler.
 */
uintptr_t arch_syscall(enum kernel_syscall number, uintptr_t a, uintptr_t b, uintptr_t c)
{
    register uintptr_t r0 __asm("r0") = number;
    register uintptr_t r1 __asm("r1") = a;
    register uintptr_t r2 __asm("r2") = b;
    register uintptr_t r3 __asm("r3") = c;
    __asm volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3) : "memory");
    return r0;
}

/**
 * @brief Stop the calling core until an interrupt or event arrives.
 * @returns None.
 */
void arch_idle(void)
{
    __asm volatile("wfe");
}

/**
 * @brief Send an event to wake idle cores.
 * @returns None.
 */
void arch_wake_cores(void)
{
    __asm volatile("sev");
}

/**
 * @brief Provide the architecture operation for core.
 * @returns Result of the operation.
 */
unsigned arch_core(void)
{
    return get_core_num();
}

/**
 * @brief Fill processor, board, serial and memory information.
 * @param info Destination for a snapshot or information structure.
 * @returns None.
 */
void arch_cpu_info(struct cpu_info *info)
{
    extern char __flash_binary_start, __flash_binary_end, __end__;
    info->chip = "RP2350";
    info->core = "Cortex-M33";
    info->architecture = "ARMv8-M Mainline";
    info->fpu = true;
    info->mpu_regions = (MPU_REG(M33_MPU_TYPE_OFFSET) & M33_MPU_TYPE_DREGION_BITS) >> M33_MPU_TYPE_DREGION_LSB;
    info->board = PICO_BOARD;
    info->clock_hz = clock_get_hz(clk_sys);
    info->ram_bytes = SRAM_END - SRAM_BASE;
    info->static_ram_bytes = (uint32_t)(&__end__ - (char *)SRAM_BASE);
    info->scratch_ram_bytes = SRAM_END - SRAM_STRIPED_END;
    info->flash_bytes = PICO_FLASH_SIZE_BYTES;
    info->firmware_bytes = (uint32_t)(&__flash_binary_end - &__flash_binary_start);
    // These are read at boot; nothing here clears or changes them.
    info->reset_reason = watchdog_hw->reason;
    for (unsigned i = 0; i < 8; i++)
    {
        info->watchdog_scratch[i] = watchdog_hw->scratch[i];
    }

    // The pico-sdk reads the processor's unique number once before main() runs.
    pico_get_unique_board_id_string(info->serial_storage, sizeof info->serial_storage);
    info->serial = info->serial_storage;
}

/**
 * @brief Read the free-running microsecond counter.
 * @returns Wrapping microsecond timestamp.
 */
uint32_t arch_micros(void)
{
    return time_us_32();
}

/**
 * @brief Return the SDK heap capacity in bytes.
 * @returns Available SDK heap bytes.
 */
uint32_t arch_heap_size(void)
{
    extern char __end__, __HeapLimit;
    return (uint32_t)(&__HeapLimit - &__end__);
}

/**
 * @brief Read kernel stack size and current-core usage.
 * @param core Core number.
 * @param size Size in bytes.
 * @param used Used supplied by the caller.
 * @returns None.
 */
void arch_kernel_stack_info(unsigned core, uint32_t *size, uint32_t *used)
{
    extern char __StackBottom, __StackTop, __StackOneBottom, __StackOneTop;
    uintptr_t bottom = core == 0 ? (uintptr_t)&__StackBottom : (uintptr_t)&__StackOneBottom;
    uintptr_t top = core == 0 ? (uintptr_t)&__StackTop : (uintptr_t)&__StackOneTop;
    *size = (uint32_t)(top - bottom);
    *used = 0;
    if (core == arch_core())
    {
        uintptr_t sp;
        __asm volatile("mrs %0, msp" : "=r"(sp));
        if (sp >= bottom && sp <= top)
        {
            *used = (uint32_t)(top - sp);
        }
    }
}

/**
 * @brief Take the scheduler spinlock and save the current interrupt state.
 * @returns Saved interrupt state to pass to arch_unlock.
 */
uint32_t arch_lock(void)
{
    return spin_lock_blocking(KERNEL_SPIN_LOCK);
}

/**
 * @brief Release the scheduler spinlock and restore interrupts.
 * @param previous Previously saved interrupt state.
 * @returns None.
 */
void arch_unlock(uint32_t previous)
{
    spin_unlock(KERNEL_SPIN_LOCK, previous);
}

/**
 * @brief Take the allocator spinlock and save the current interrupt state.
 * @returns Saved interrupt state to pass to arch_heap_unlock.
 */
uint32_t arch_heap_lock(void)
{
    return spin_lock_blocking(HEAP_SPIN_LOCK);
}

/**
 * @brief Release the allocator spinlock and restore interrupts.
 * @param previous Previously saved interrupt state.
 * @returns None.
 */
void arch_heap_unlock(uint32_t previous)
{
    spin_unlock(HEAP_SPIN_LOCK, previous);
}

/**
 * @brief Handle the systick exception.
 * @returns None.
 */
void isr_systick(void)
{
    kernel_tick();
}

/**
 * @brief Handle a MemManage fault and terminate an unprivileged process when possible.
 * @param exception_return Exception return supplied by the caller.
 * @param frame Frame supplied by the caller.
 * @returns None.
 */
void kernel_memmanage(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    uint32_t address = fault_address(cfsr);
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, address, fault_pc(frame), 1))
    {
        scb_hw->cfsr = 0xffu;
        return;
    }

    panic("kernel memory fault CFSR=%08lx PC=%08lx addr=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)cfsr, (unsigned long)fault_pc(frame), (unsigned long)address,
          (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

/**
 * @brief Handle a UsageFault and terminate an unprivileged process when possible.
 * @param exception_return Exception return supplied by the caller.
 * @param frame Frame supplied by the caller.
 * @returns None.
 */
void kernel_usagefault(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, 0, fault_pc(frame), 2))
    {
        scb_hw->cfsr = cfsr & 0xffff0000u;
        return;
    }

    panic("kernel usage fault CFSR=%08lx PC=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)cfsr, (unsigned long)fault_pc(frame),
          (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

/**
 * @brief Handle a HardFault and terminate an unprivileged process when possible.
 * @param exception_return Exception return supplied by the caller.
 * @param frame Frame supplied by the caller.
 * @returns None.
 */
void kernel_hardfault(uint32_t exception_return, const uint32_t *frame)
{
    uint32_t cfsr = scb_hw->cfsr;
    uint32_t address = fault_address(cfsr);
    if ((exception_return & 4u) && kernel_process_fault_details(cfsr, address, fault_pc(frame), 3))
    {
        return;
    }

    panic("kernel hard fault HFSR=%08lx CFSR=%08lx PC=%08lx addr=%08lx EXC=%08lx frame=%08lx",
          (unsigned long)scb_hw->hfsr, (unsigned long)cfsr, (unsigned long)fault_pc(frame),
          (unsigned long)address, (unsigned long)exception_return, (unsigned long)(uintptr_t)frame);
}

/**
 * @brief Enter the MemManage handler with the interrupted frame.
 * @returns Transfers control to kernel_memmanage.
 */
__attribute__((naked)) void isr_memmanage(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_memmanage");
}

/**
 * @brief Enter the UsageFault handler with the interrupted frame.
 * @returns Transfers control to kernel_usagefault.
 */
__attribute__((naked)) void isr_usagefault(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_usagefault");
}

/**
 * @brief Enter the HardFault handler with the interrupted frame.
 * @returns Transfers control to kernel_hardfault.
 */
__attribute__((naked)) void isr_hardfault(void)
{
    __asm volatile("mov r0, lr\n tst lr, #4\n ite eq\n mrseq r1, msp\n mrsne r1, psp\n b kernel_hardfault");
}

/**
 * @brief Initialize the calling core and enter its first scheduled context.
 * @returns Never returns.
 */
__attribute__((noreturn)) static void start_this_core(void)
{
    // Lowest priority for both kernel exceptions. A switch then never happens
    // in the middle of another interrupt handler, and because they share a
    // priority, the tick and the switch never interrupt each other either.
    exception_set_priority(PENDSV_EXCEPTION, PICO_LOWEST_IRQ_PRIORITY);
    exception_set_priority(SYSTICK_EXCEPTION, PICO_LOWEST_IRQ_PRIORITY);
    exception_set_priority(SVCALL_EXCEPTION, PICO_DEFAULT_IRQ_PRIORITY);
    scb_hw->shcsr |= M33_SHCSR_MEMFAULTENA_BITS | M33_SHCSR_USGFAULTENA_BITS;
    scb_hw->ccr |= M33_CCR_DIV_0_TRP_BITS;
    __asm volatile("dsb\n isb" : : : "memory");
    fpu_init();
    mpu_init();
    if (!flash_safe_execute_core_init())
    {
        panic("core %u: flash lockout could not start", arch_core());
    }

    start_tick();

    // This core's kernel_current is still NULL, so isr_pendsv has nothing to
    // save and simply loads the core's first thread. The context that called
    // this function is abandoned.
    arch_pend_switch();

    panic("core %u: first context switch did not happen", arch_core());
}

/**
 * @brief Initialize each core and start the second core and scheduler.
 * @returns None.
 */
void arch_start(void)
{
    gpio_set_irq_callback(gpio_irq_callback);
    irq_set_priority(IO_IRQ_BANK0, PICO_DEFAULT_IRQ_PRIORITY);
    irq_set_enabled(IO_IRQ_BANK0, true);
    irq_add_shared_handler(DMA_IRQ_0, dma_irq_callback, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_priority(DMA_IRQ_0, PICO_DEFAULT_IRQ_PRIORITY);
    irq_set_enabled(DMA_IRQ_0, true);
    spin_lock_claim(PICO_SPINLOCK_ID_OS1);
    spin_lock_claim(PICO_SPINLOCK_ID_OS2);
    // The pico-sdk wakes core 1 and has it call start_this_core() on a stack
    // of its own, which its interrupt handlers then keep using.
    multicore_launch_core1(start_this_core);

    start_this_core();
}
