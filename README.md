# rp2350_kernel

A small, readable process kernel for the Raspberry Pi Pico 2 (RP2350,
Arm Cortex-M33). The kernel runs privileged; application processes run
unprivileged and have private stacks and heaps. The trusted console starts at
boot and provides UART and optional USB serial access.

RP2040 and RP2350 RISC-V are not supported. The `v0.1` branch is the earlier
snapshot; `main` is the current implementation (1.05). See
[CHANGELOG.md](CHANGELOG.md) for the differences from 1.00 through 1.05.

## Why this project exists

Linux is a good fit for many systems, but it usually brings a larger hardware
and software footprint: external RAM and storage, a longer boot sequence, and
more to configure and maintain. At the other extreme, MCU firmware can be
small and quick to start but difficult to diagnose when several things are
happening at once. This project explores the middle ground: a small kernel
for the RP2350 that boots quickly, stays readable, and gives independent
tasks a familiar way to run and report what they are doing.

### What the kernel provides

- **Fast startup and familiar apps.** Apps use a conventional C entry point,
  `int main(int argc, char **argv)`, and can take parameters from the console.
- **A console you can attach to.** Apps can print through a `printf`-style
  helper. Output is shown when the process is foreground or attached; it is
  suppressed in the background. This lets you inspect an app without keeping
  it in the foreground all the time.
- **Isolation between apps.** Privileged kernel execution, MPU protection and
  private process memory help contain a faulty app rather than letting it
  corrupt neighboring processes.
- **Visible diagnostics.** Kernel and process messages capture errors and
  warnings in `dmesg`. Process crashes are always logged; they are printed to
  the console only when that process owns it (foreground or attached). The
  current log is volatile; persistent logging is a possible future addition.
- **A shared view of data.** The key-based shared-value dictionary lets apps
  publish values for others to read. `shared` shows a snapshot; `watch shared`
  refreshes it continuously. It can hold scalar values, strings and byte
  arrays such as CAN frames.
- **A view of system pressure.** `top` shows CPU and RAM usage and the
  process/thread tree, including wait time. It helps identify busy or starved
  work and decide whether code needs tuning or a larger processor is needed.
- **Dual-core scheduling without manual management.** The scheduler can move
  ready threads between the two cores; apps do not need to manage that
  migration themselves.
- **Access to programmable I/O.** The RP2350's 12 PIO state machines provide
  a flexible way to implement peripheral timing and protocols while keeping
  that work off the CPU cores.
- **Remote entry to BOOTSEL.** The `usbboot` command lets the device enter USB
  bootloader mode without a custom bootloader. A future updater could validate
  firmware before writing it and provide recovery if an update leaves the
  device unbootable, such as a BOOTSEL/flash-pin recovery path at power-up.
- **Multi-Threadded** The apps can be writted in a keep-it-simple fashion. They don't
   need to know what other apps are doing, their timing mechanics etc. The
   simply just need know how to do their own job!

### Where this can lead

Sensor apps can be written like small, reusable components: command line
configuration selects the SPI channel, chip select, frequency and shared key for the
result. The same firmware could then serve many different circuit boards by simply
changing the configuration file. A central key-based settings area could let a main
application read sensor values and make decisions, or let a communications
app relay them to another processor, such as an STM32 driving a graphical
interface.

## Build and flash

Install the Pico SDK, the Arm GCC toolchain, CMake and Make. Set
`PICO_SDK_PATH` to the SDK directory. The default board is `pico2`.

```sh
cmake -S . -B build-pico2 -DPICO_BOARD=pico2
cmake --build build-pico2
```

Hold BOOTSEL while connecting the board, then copy
`build-pico2/rp2350_kernel.uf2` to the USB drive. Use separate build directories for
different configurations.

| Option | Default | Purpose |
|---|---:|---|
| `RP2350_KERNEL_ARENA_SIZE` | `8192` | Bytes per process arena; 32-byte multiple, minimum 256 |
| `RP2350_KERNEL_SHARED_POOL_SIZE` | `4096` | Packed shared-value pool; minimum 256 bytes |
| `RP2350_KERNEL_CONSOLE_BAUD` | `1000000` | UART baud rate; use `115200` for a slower adapter |
| `RP2350_KERNEL_CONSOLE_USB` | `ON` | Enable USB CDC alongside UART |
| `RP2350_KERNEL_CLOCK_MHZ` | `350` | Boot-stage clock variant for the overclock build |
| `OVERCLOCK` | off | Enable the unsupported 350 MHz configuration |

The 350 MHz build uses a 12 MHz crystal, a 1050 MHz VCO and post-dividers 3
and 1. The SDK raises core voltage to 1.30 V if necessary; stability is not
guaranteed on every chip. Flash runs at 50 MHz and the USB PLL remains 48 MHz.
Omit `-DOVERCLOCK=ON` to use the SDK stock clock.

## VFS and SD cards

The `mount` app attaches SPI storage to the kernel VFS:

```text
mount --type spi --spi 1 --sclk 26 --mosi 27 --miso 24 --cs 25
mount --status
mount --unmount
fdisk
```

Successful mounts record the detected device type, product, revision,
manufacturer/OEM, serial, sector size/count and capacity in `dmesg`.

The built-in filesystem layer currently supports FAT32 short filenames. The
VFS owns a system working directory, used by relative paths:

```text
ls
cd /folder
cat file.txt
touch new.txt
mkdir folder
cd folder
cd ..
rm new.txt
cd /
```

Create and inspect deterministic test data with:

```text
testdisk --size 8192 --file sample.txt
cat sample.txt
hexdump sample.txt
vfshex 0
```

`touch` creates an empty FAT32 8.3 file, `mkdir` creates a directory, and
`rm` removes empty files or directories. Long filenames, file-content writes,
and recursive removal are not supported yet.

## Console

UART0 is GP0 TX / GP1 RX, 8N1. Connect a 3.3 V UART adapter with crossed TX/RX
and common ground; do not connect a normal PC RS-232 voltage. USB CDC identifies
as `PICO RP2350 Kernel Console`, retaining USB ID `2e8a:0009`.

| Command | Behavior |
|---|---|
| `help [command]` | List commands or describe one |
| `run [--stack bytes] <command> [args]` | Start a background process and print its PID |
| `attach <pid>` | Bring a background process to the foreground; Ctrl-C detaches |
| `kill [-f] <pid>` | Request graceful cancellation, or force termination with `-f` |
| `top` | One process/thread-tree snapshot |
| `watch [-n ms] <command> [args]` | Repeat a command; `-n` is integer milliseconds |
| `shared` | Show the packed shared-value dictionary |
| `test 0`, `test 1`, `test 2` | Exercise stack overflow, illegal memory and divide by zero |
| `test 3` / `test publish` | Register and publish example shared values |
| `test 5 1` / `test 5 2` | Bounce a colored square or run Doom-style fire on the ST7789T3 |
| `thread [-n N]` | Run nested workers for 20 seconds, up to available slots |
| `counter [period_ms]` | Periodically publish a counter in shared memory |
| `blink [--alarm] [period_ms]` | Toggle Pico 2 GPIO25; default 250 ms |
| `hx711 --clock <pin> --data <pin> --key <key> [--gain <gain>]` | Read an HX711 via PIO; gain 128 (A), 32 (B), or 64 (A) |
| `cst816d (--irq <pin>|--no-irq) [--baud <hz>] [--key <prefix>] [--poll <ms>]` | Read the Waveshare touch controller and publish touch state/coordinates |
| `st7789t3 --mosi <pin> --sclk <pin> --cs <pin> --dc <pin> [options]` | Drive an ST7789T3 and expose a writable RGB565 framebuffer |
| `startup` | List persistent startup entries |
| `dmesg` | Print the kernel message ring, oldest first |
| `reboot` | Reboot the flashed firmware |
| `usbboot` | Enter BOOTSEL USB drive mode |

Enter submits a line of up to 200 characters. Left/Right and Home/End move the cursor; Backspace and
Delete edit at the cursor. Up/Down recalls the last 25 commands since boot and
restores the current draft. Ctrl-A/E move to the start/end, Ctrl-U/K delete
to the start/end, Ctrl-W deletes the previous word, Ctrl-L redraws the prompt,
and Ctrl-C clears the line at the prompt. At a foreground process, Ctrl-C
requests cancellation; a second Ctrl-C forces it. Foreground output is shown;
background output is discarded and background processes receive no keys.

`top` and `shared` print one frame. Use `watch -n 1000 top` or
`watch -n 500 shared` for live updates. `watch` owns terminal clearing and
DEC2026 framing. The task table shows nested threads under their spawning
thread; if that parent has ended, surviving children appear under the process.
The command column truncates long lines without changing the 128-column frame.

## Processes and threads

A process owns an arena, its private heap and its initial thread. Nested
threads share the process heap and permissions but have separate stacks and
register contexts. A thread can spawn another thread. `process_current_id()`
returns the owning process ID; `thread_current_id()` returns the scheduler
thread ID. `kernel_process_info()` reports both, plus the immediate parent
thread ID. Use `process_cancel()`, `process_exists()` and `process_cancelled()`
for scheduler IDs, including nested threads; `process_cancelled()` also
observes cancellation of the owning process.

There are 32 total scheduler slots, shared by initial process threads and
nested workers. The two cores use a shared round-robin cursor and one
millisecond time slice. A thread may migrate between cores; it is never run
on both at once. Idle threads are kernel-only execution contexts and cannot
be killed. Process exit or forced kill releases child threads and resources.
GPIO and hardware-alarm events wake their waiters into a FIFO ahead of normal
ready threads. IRQ-woken threads run in event order, then return to normal
round-robin scheduling. Each core gives a normal ready thread a turn after an
IRQ turn, so sustained IRQ traffic cannot starve ordinary work. Ordinary
semaphore and mutex wakes are not prioritized.
Graceful cancellation is cooperative; apps must observe `process_cancelled()`.
`kernel_load_info()` reports measured idle microseconds per core.

Each arena is allocated on demand and is reusable after the process leaves
its core. The default layout is a 32-byte guard, a fixed stack (2 KiB by
default), and the remaining private heap. The MPU maps flash, the current
stack and heap, and fixed shared RAM; stacks and heaps are non-executable.
The Cortex-M33 `PSPLIM` and stack-fill checks detect stack overflow.
Known process faults are logged and terminate only the affected process.

The GPIO IO registers and their atomic aliases are mapped as device memory, so
native direction/output/input calls need no SVC per toggle. Pad registers
remain privileged: apps use `kernel_gpio_init`, `kernel_gpio_set_function`
and `kernel_gpio_pulls`. The GPIO coprocessor is enabled on both cores. Pins
are shared between apps. The SIO FIFO and spinlocks remain privileged.
`blink` uses GPIO25 on Pico 2; Pico 2 W uses a wireless-chip LED instead and
is not supported by that app.

`kernel_gpio_irq_open(pin, events)` claims rising/falling GPIO edges for a
process; `kernel_gpio_irq_wait(handle, timeout_ms)` wakes on an event or
timeout, and `kernel_gpio_irq_close(handle)` releases it. The kernel signals
the process from the IRQ handler but never runs application code there.

The SPI0/1, I2C0/1, ADC and PWM register blocks are mapped as device memory.
SPI formatting and transfers can use native SDK calls without an SVC. Reset
and clock registers remain privileged, so apps use `kernel_spi_init(bus, baud)`,
`kernel_spi_deinit(bus)`, `kernel_spi_set_baudrate(bus, baud)` and
`kernel_spi_get_baudrate(bus)` instead of the SDK init, deinit and baud helpers.
They return the actual baud rate, or zero when unavailable; `deinit` returns
whether an initialized bus was released. Reinitializing a bus changes its baud
without resetting its format. Buses are not initialized at boot.
The SDK SPI transfer functions are placed in executable flash for processes.
SPI buses are shared, so apps must coordinate if using the same bus. The
MAX31865 driver uses software chip select; for example, on Pico 2 SPI0 use
`max31865 --spi 0 --mosi 7 --miso 4 --sclk 6 --cs 9 --key Fuel [--baud 1000000]`.
Use `kernel_bus_lock(KERNEL_BUS_SPI, bus)` or `kernel_bus_lock(KERNEL_BUS_I2C, bus)`
around a complete transaction, including chip select and any repeated START,
then `kernel_bus_unlock()`. Hold it during baud/format changes too. The locks
are kernel-owned, cancelable, and automatically released on thread exit.
PWM has no bus-wide transaction lock; separate slices are independent, but
channels on one slice share its divider and wrap, so coordinate those settings
with `kernel_bus_lock(KERNEL_BUS_PWM, slice)` when sharing a slice.
The driver performs one-shot conversions and publishes `NaN` for temperature
and resistance when the sensor reports a fault; the raw code and fault status
remain available for diagnostics.
I2C is initialized by apps through `kernel_i2c_init(bus, baud)`. ADC and PWM
initialization is not enabled by this mapping alone; their
drivers must arrange any privileged setup separately. The timers remain
privileged.

## Waveshare RP2350-Touch-LCD-2

This board uses the RP2350A and has 16 MiB of flash. Build with
`cmake -S . -B build-waveshare -DPICO_BOARD=waveshare_rp2350_touch_lcd_2`
then `cmake --build build-waveshare`. The board header also configures UART0
on GP0/GP1 and I2C0 on GP12 SDA / GP13 SCL.

`cst816d` reads the onboard CST816D at address `0x15` and publishes
`touch:pressed` (bool), `touch:x` (u16), and `touch:y` (u16). The default
output size is 320x240; `--width <pixels>` and `--height <pixels>` scale the
coordinates to another size, with the panel orientation retained.
Use `--key <prefix>` to change `touch` and `--poll <ms>` to change the
default 100 ms idle fallback interval. While pressed, the fallback is capped
at 20 ms so releases are detected promptly. `--baud <hz>` selects 10,000–400,000 Hz;
the default is 400,000 Hz. This changes the shared I2C bus speed, so choose
a rate supported by any other devices on it. Choose `--irq <pin>` (GP29 on
Waveshare) for rising/falling edge wakeups, or `--no-irq` for polling only;
one of these is required.
Coordinates are retained on release; `touch:pressed`
becomes false. The driver does not touch reset unless `--reset <pin>` is
provided; on Waveshare GP20 is shared with the LCD and pulsing it resets both.
The ST7789T3 display is not driven by this command. For example:
`cst816d --irq 29 --width 320 --height 240`.

`st7789t3` drives the same board's display. All GPIOs are parameters:
`--mosi`/`--din`, `--sclk`/`--clk`, `--cs`, `--dc`, optional `--reset`/`--rst`
and `--bl`/`--backlight`. `--spi <0|1>` defaults to 0; MOSI and SCLK must
match that hardware controller. SPI defaults to 20 MHz. Other options are
`--baud <hz>`, `--width <pixels>` (240), `--height <pixels>` (320),
`--rotation <0|90|180|270>`, `--key <name>` (`st7789t3`), `--no-invert`,
`--bl-active-low`, `--brightness <0-255>` (255), `--poll <1-1000 ms>` (10)
and `--test` for color bars. Brightness uses PWM: 0 is off and 255 is full.
Rotation swaps the logical width and height for 90/270 degrees. For example:

```text
st7789t3 --spi 0 --mosi 19 --sclk 18 --cs 17 --dc 16 --bl 15 --rst 20 --brightness 128 --test
```

GP20 is shared with touch reset; omit `--rst` if another process owns that
reset, or reinitialize touch after resetting the display. The driver sends
dirty rectangles using a process-owned DMA channel and native 16-bit SPI words.
Full-width contiguous regions use one DMA transfer; padded or partial rows
use one transfer per row. `--no-dma` selects blocking 16-bit SPI for comparison;
software SPI is not supported.

`kernel_clock_hz()` exposes the configured system clock without a syscall.
`wait_us()` uses it with the Pico SDK cycle-based busy-wait helper for short
delays; it does not access timer registers. It may run longer if an interrupt
preempts the core. Use `process_sleep()` when scheduler-based timing is enough.

## Shared values

`shared.h` exposes a kernel-managed dictionary accessed through SVC. Values
have a 25-byte key, timestamp, zero-based index, type, capacity, length,
update count and packed payload. The maximum payload is 256 bytes. Scalars
are little-endian; strings and byte arrays preserve their bytes.

- `shared_register(key, type, max_len)` is idempotent for matching type and capacity.
- Unpublished scalar values display as `0`; registration does not increment
  their publication count or set a timestamp.
- `shared_publish(key, value, len)` rejects oversized data and increments the per-key count.
- `shared_read(key, out, capacity)` and `shared_snapshot(index, out, capacity)` retrieve values.
- `shared_lookup(key)` resolves a registered key once to a stable
  `const struct shared_view *`; `shared_view_read(view, out, capacity, &len)`
  then copies a consistent value without further SVCs. The view is read-only
  by convention; publish through the kernel. Registration and publication
  remain SVC-backed.
- For example, resolve `touch:x` once, then call `shared_view_read()` with a
  `uint16_t` destination. A lookup returns `NULL` until the key is registered.
- `shared_count()` and `shared_info()` report pool usage.

Registration and publication are atomic across cores. The pool is separate
from fixed shared RAM used by the console and process registry.

### Named writable framebuffer

`shared.h` also exposes one named RGB565 framebuffer in the MPU-mapped shared
region. The driver claims it once with `shared_region_claim(name, width, height)`;
apps resolve it with `shared_region_lookup(name)`. The region is read/write for
all apps and remains kernel-owned. The default 240x320 frame uses 153,600
bytes, plus a 64-byte header; the maximum is 320 pixels on either axis and
153,600 bytes including stride padding. The existing dictionary limit remains
256 bytes per value.

Use `shared_region_lock(region)`, write through `shared_region_pixel(region, x, y)`
or the native RGB565 `pixels` array, then call `shared_region_unlock(region)`.
Mark changes with `shared_region_dirty(region, &rect)` using a
`struct shared_region_rect` with `x`, `y`, `width` and `height`. This writes
an atomic 32x32 tile bitmap directly in shared RAM; no SVC is needed for
dirty notifications or brightness updates. The driver polls and sends the
bounding rectangle of changed tiles. The mutex uses the existing generic
kernel mutex SVC and is automatically released when its holding thread exits.
Only the driver can release the region; its exit also releases it automatically.
A cached pointer remains mapped, but lookup returns `NULL` while unclaimed;
check `generation` if retaining it across a driver restart.

Apps can call `shared_region_set_brightness(region, 0..255)` to change PWM
brightness without an SVC; `shared_region_brightness(region)` reads it. The
driver also registers and publishes `st7789t3:width` (u16), `st7789t3:height`
(u16), `st7789t3:bitdepth` (u8, 16) and `st7789t3:brightness` (u8, 0–255).
Apps can also publish a `uint8_t` to `st7789t3:brightness` to control the
backlight; the driver reads that dictionary entry without an SVC per poll and
keeps it synchronized with direct region updates. `--key` changes the prefix
(up to 13 characters).

`test 5 1` (or `test 5`) bounces a 4x4 colored square with a 1-pixel black
border. `test 5 2` runs a Doom/PSX-style fire effect. Both clear the display
at startup and use `st7789t3` by default; append `--key <display>` for a
custom driver key. Start the display driver first. The defaults are 60 FPS
for the ball and 30 FPS for fire; append `--fps <1-1000>` to cap them or
`--fps 0` to run uncapped. Fire marks the entire framebuffer each frame.
The foreground test prints measured render FPS and, for fire, completed
display FPS once per second; these can differ when SPI is the bottleneck.

## Startup configuration

`startup` is a shell command; run it directly in the console:

```text
startup
startup --add --restart 1 counter 100
startup --disable 0
startup --enable 0
startup --restart 0 0
startup --delete 0
```

Indices are zero-based and reused after deletion. New entries are enabled;
up to 16 commands are stored. The final 4 KiB flash sector holds one
configuration. On the default Pico 2 (4 MiB flash), its offset is `0x3ff000`
and its mapped address is `0x103ff000`; the new image occupies 3,328 bytes at the
start of that sector. The linker reserves the last 128 KiB for startup and
the RP2350-E10 UF2 workaround, keeping them in separate 64 KiB flash blocks.
The workaround block is marked ignore and targets `0x103eff00` on Pico 2,
rather than the SDK default `0x10ffff00`, which can alias the final physical
flash sector on smaller flash parts. This keeps it away from startup data
even if a bootloader does not honor the ignore flag or erases a whole block.
The normal UF2 data blocks write only the firmware image. A full-chip erase or
a tool that explicitly overwrites the startup sector will erase the
configuration. Configurations stored in the former second-last sector are not
migrated automatically. There is no backup: an interrupted flash write can
lose the configuration. Writes use the SDK two-core flash lockout.
Commands can contain up to 200 characters.
Enabled commands launch in index order; normal apps run in the background
and shell commands run in the console. Launches and arguments are logged
to `dmesg`.
`--restart 1` immediately after `--add` enables automatic restart for a
background startup app; `0` disables it. Later `--restart` tokens are passed
to the app unchanged. Change an existing entry with
`startup --restart <index> <0|1>`. Faults and nonzero app exits trigger retries
after 0, 50, 200, 500 and 1000 ms; after five retries, another crash stops
automatic restarts. Normal exits, graceful cancellation and forced kills do
not restart. Shell commands cannot be configured to restart.

## Hardware alarms

`kernel_alarm_create(period_ms)` creates a repeating, process-owned hardware
alarm; `kernel_alarm_wait(id)` waits for a signal and `kernel_alarm_cancel(id)`
cancels it. The callback only signals a waiter; it never executes application
code in interrupt context. The scheduler still decides when the awakened
thread runs. `blink --alarm 250` demonstrates this; plain `blink 250` uses
the scheduler's tick-based `process_sleep()` instead.

## HX711 driver

The HX711 driver keeps its PIO program in `src/apps/drivers/hx711.c`.
It waits for DOUT to go low, shifts 24 bits, and emits the gain-dependent
extra pulses without CPU timing. The kernel claims and releases the state
machine for the process; the app polls its FIFO and publishes signed
`SHARED_TYPE_I32` readings. The default is channel A/gain 128; gain 32
selects channel B and gain 64 selects channel A. For example:
`hx711 --clock 4 --data 5 --key test` or
`hx711 --data 5 --key test --gain 64 --clock 4`. The key may also be
positional. The startup message shows the PIO block and state machine assigned
to the process, plus the 1-based handle. The clock pin is held low
when the driver exits. The converter's timing is independent of scheduler
preemption; only publication is scheduled by the CPU.

## Source layout

| File | Role |
|---|---|
| [src/main.c](src/main.c) | Command registration, boot diagnostics, console service creation and scheduler start |
| [src/kernel.c](src/kernel.c), [src/kernel.h](src/kernel.h) | Scheduler, process/thread lifecycle, SVCs, heap, alarms and shared values |
| [src/arch_cortex_m.c](src/arch_cortex_m.c), [src/arch.h](src/arch.h) | MPU, privilege, SysTick, fault handling, hardware alarms and SDK integration |
| [src/switch_cortex_m33.S](src/switch_cortex_m33.S) | PendSV context save/restore and SVC entry |
| [src/console.c](src/console.c), [src/console.h](src/console.h) | Console input, editing, history and output lock |
| [src/process.c](src/process.c), [src/process.h](src/process.h) | Command lookup, process sessions and foreground routing |
| [src/startup.c](src/startup.c), [src/startup.h](src/startup.h) | Persistent startup configuration |
| [src/shared.h](src/shared.h) | Packed shared-value format and API |
| [src/runtime.ld](src/runtime.ld) | Runtime helpers in flash and startup-sector reservation |

To add a command, add its descriptor to `processes[]` in `src/main.c`.
Registration is validated before the scheduler starts; descriptors must have
unique names and an entry point.
