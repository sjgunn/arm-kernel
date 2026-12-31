# Changelog

## 1.05 (2026-12-31)

### VFS and storage

- Added a queued, SVC-backed VFS and `mount` app for SPI storage. Mounts report
  detected SD/SDHC identity, requested and actual SPI baud, serial, geometry and
  partition information in `dmesg`.
- Added a native FAT32 layer with MBR/FAT32 boot-sector parsing, cluster-chain
  traversal, 8.3 case flags, relative paths and a system working directory.
- Added read-only `ls`, `cat` and `hexdump`, plus `cd`, `touch`, `mkdir` and
  safe removal of empty directories and files. `ls` displays a framed attribute
  and timestamp view; `fdisk` displays card and partition geometry.
- Added `vfshex` for mounted-sector inspection and `testdisk` for deterministic
  file creation. FAT writes allocate cluster chains, update every FAT copy and
  use ACMD23/CMD25 multi-block writes for contiguous clusters.
- Published `vfs:mounted`, `vfs:type`, `vfs:size` and `vfs:serial` shared values.
  SD write statistics can report busy time, maximum block latency and operation
  counts after the streaming benchmark.

### Sensors and shared data

- Added QMI8658A IMU and MCP3008 ADC drivers with configurable hardware buses,
  pins and shared-value publication. MCP3008 includes a lock-free sample ring
  for applications that need every conversion.

### Console and protection

- Added USB mount detection and ANSI terminal-size probing on connection.
  Terminal dimensions are cached in shared console state for framed apps.
- Kept GPIO pad configuration privileged. Apps now use kernel GPIO init,
  function-select and pull SVC helpers, while native GPIO direction and
  input/output operations remain directly mapped.
- Restored and documented the 8 KiB per-process arena default; bulk VFS test
  data is held in kernel/VFS storage rather than enlarging every process.

## 1.04 (2026-12-28)

### Display and framebuffer

- Added `st7789t3`, a configurable hardware-SPI display driver for the
  Waveshare 240x320 panel. It supports explicit GPIOs, SPI bus and baud,
  rotation, optional reset/backlight, inversion, polling, and a color-bar test.
- Added a named, writable RGB565 framebuffer in MPU-mapped shared RAM:
  153,600 bytes for 240x320 plus a 64-byte header. Apps can look it up
  by name, lock it with the existing mutex, draw directly, and mark dirty
  32x32 tiles without a dedicated SVC.
- Added PWM backlight control from 0 to 255, configurable at startup or at
  runtime through the shared region and `st7789t3:brightness`. The driver
  also publishes width, height and bit depth.
- Added process-owned SPI DMA with IRQ completion and cleanup. Full-width
  contiguous frames use one DMA transfer; partial or padded rectangles use
  one transfer per row. Native 16-bit SPI words remove the per-pixel byte
  swap. `--no-dma` retains blocking 16-bit SPI for comparison.

### Demos and diagnostics

- Added `test 5 1` (also `test 5`) for a bouncing 4x4 colored square with
  a 1-pixel black erase border, and `test 5 2` for Doom/PSX-style fire.
- Added `--fps <0|1-1000>`; zero is uncapped. Foreground output reports
  render FPS and, for full-frame fire, completed display FPS.
- Added `test 4 [0-255]` for setting display brightness through shared memory.
- Added boot-time JEDEC flash identification, manufacturer/type names and
  capacity reporting, plus system/peripheral clock diagnostics. Invalid flash
  capacity codes report zero rather than shifting outside the 32-bit range.
- Published boot metadata in shared memory: `kernel:version`, CPU chip/core,
  core count, system/peripheral clocks, serial and SRAM size, plus flash
  manufacturer, type and capacity.
- Reduced the CST816D process stack to 1 KiB and removed redundant HX711
  prefixes from process messages.

## 1.03 (2026-12-26)

### Scheduling and crash diagnostics

- IRQ-woken threads now run ahead of ordinary ready threads, in FIFO event
  order. Each core gives an ordinary ready thread a turn after an IRQ turn
  when available, so sustained interrupts cannot starve normal work.
- Process crashes are always recorded in `dmesg`. Fault diagnostics are
  printed to the console only if the process owns it (foreground or
  attached); background crashes no longer interrupt the console. Nested
  thread faults use their owner process's console status.

### Startup recovery

- Added an opt-in restart flag for background startup apps. `--add`,
  `--delete`, `--disable` and `--enable` are prefixed options; use
  `startup --add --restart <0|1> <command> [args]` when adding an app or
  `startup --restart <index> <0|1>` to change an existing entry.
- Faults and nonzero app exits trigger up to five retries, with delays of
  0, 50, 200, 500 and 1000 ms. Another crash stops automatic restarts.
  Normal exits, graceful cancellation and forced kills do not restart;
  shell commands cannot be configured to restart.
- Added a RESTART column to the startup table and a kernel exit-reason ring
  for tracking normal, crashed, cancelled and killed processes.

### Shared memory and peripheral coordination

- Added `shared_lookup()` to resolve a key once to a stable mapped view.
  `shared_view_read()` then copies consistent values without an SVC per read;
  registration and publication remain kernel-managed.
- Fixed unpublished scalar values to display as zero rather than
  uninitialized data. Published boolean values display as `true` or `false`.
- Added kernel-owned, cancelable locks for I2C0/1, SPI0/1 and PWM slices
  0–11, with automatic release when a thread exits. The I2C and SPI drivers
  hold their bus locks across complete transactions; channels on the same PWM
  slice must coordinate because they share divider and wrap settings.
- Added GPIO edge IRQ handles with rising/falling event wakeups and optional
  timeouts, plus privileged I2C initialization for applications.

### Touch hardware

- Added `cst816d` touch driver. The driver publishes touch state and raw 
  coordinates, supports IRQ wakeups with a polling fallback, and requires an 
  explicit IRQ or `--no-irq` choice. Reset is optional and not assumed.

## 1.02 (2026-12-24)

### Peripheral access and drivers

- Mapped SPI0/1, I2C0/1, ADC and PWM registers as device memory for
  unprivileged apps. The timers remain privileged.
- Added kernel SPI initialization, deinitialization, baud-rate setting and
  baud-rate reading. SPI buses are initialized by apps rather than at boot;
  repeated initialization changes baud without resetting an initialized bus.
  Native SPI formatting and transfers remain syscall-free, and the SDK transfer
  routines are placed in executable flash so processes can call them.
- Added process-owned PIO allocation, flash-resident program loading, FIFO
  reads and cleanup for the RP2350's 12 state machines.
- Added `hx711` with a PIO program in the driver source. It waits for DOUT,
  clocks and samples 24 bits, selects A/128, B/32 or A/64 gain, and publishes
  signed readings. The command supports `--clock`, `--data`, `--key`
  and `--gain`.
- Added `max31865` for SPI RTD readings. It supports configurable bus, pins,
  baud, filter, wiring, reference resistance and nominal resistance; triggers
  one-shot conversions after bias settling; and publishes raw ADC and fault
  status alongside temperature and resistance. Faults publish `NaN` for
  temperature and resistance instead of treating them as valid readings.

### Console and flash

- Increased console command lines to 200 characters and expanded reserved
  process state while preserving 2 KiB of public fixed shared RAM.
- Expanded startup entries to store 200-character commands in the final flash
  sector; the new image occupies 3,328 bytes. The former format is ignored.
- Redirected the RP2350-E10 UF2 workaround block away from the final flash
  sector to a separate 64 KiB block. The linker reserves the final 128 KiB
  for startup and the workaround, so normal UF2 updates preserve startup data.
- Added `kernel_clock_hz()` and cycle-based `wait_us()` helpers for short
  delays without timer-register access or a clock-frequency syscall.

## 1.01 (2026-12-23)

### Kernel and protection

- Dropped RP2040 and RP2350 RISC-V support; the current target is the RP2350
  Arm Cortex-M33, with Pico 2 as the default board.
- Added privileged kernel and idle contexts, unprivileged application
  processes, and an SVC boundary for controlled kernel operations.
- Added MPU protection for flash, the current process stack and heap, and
  fixed shared RAM. Stacks and heaps are non-executable; `PSPLIM` and stack
  checks detect overflow.
- Added private process arenas allocated on demand, with separate stacks and
  process-owned heaps. Arenas are reusable after their process leaves its core.
- Added process IDs and lifecycle APIs, a trusted console service, and
  process-owned resource cleanup. Known faults terminate the affected process
  and are logged instead of stopping the whole kernel.
- Added nested threads: a thread can spawn another thread in the same process,
  sharing its heap and permissions while retaining its own stack. Scheduler
  snapshots report the process ID and immediate parent thread ID.
- Added process-owned repeating hardware alarms. The callback wakes a waiter;
  it does not execute application code in interrupt context.
- Mapped GPIO IO/PADS registers and atomic aliases as device memory and enabled
  the RP2350 GPIO coprocessor on both cores so applications can use native SDK
  GPIO calls without an SVC per toggle.
- Removed legacy thread aliases and raw-pointer creation APIs, legacy idle-tick
  samples, and quarantine accounting. CPU reporting uses measured idle
  microseconds per core.

### Console and apps

- Added 25-command console history, cursor editing with Left/Right and
  Home/End, Backspace/Delete, and common Ctrl shortcuts. Up/Down restores the
  draft when returning from history.
- Added `watch` to repeat a command in the same process; it owns terminal
  clearing and DEC2026 framing. The interval is an integer number of
  milliseconds.
- Added `shared` to display the shared-value dictionary as a framed table,
  including index, key, type, length/capacity, update count, age and value/hex.
- Added `startup` to list, add, delete, enable and disable startup commands.
  Up to 16 entries persist in the final 4 KiB flash sector and launch in index
  order at boot. The former second-last sector is ignored; there is no backup
  sector if a flash write is interrupted.
- Added `test` for stack overflow, illegal memory access, divide by zero, and
  shared-value publication. Oversized shared writes are rejected.
- Updated `top` to show nested threads beneath their parent, fit long command
  lines to the 128-column frame, and report CPU usage across both cores.
- Updated `thread` to run real nested workers with independent counters;
  it also exercises floating-point work and prime checks.
- Reworked `blink` as a foreground/background process with a sleep mode and
  an optional `--alarm` hardware-timer mode. The app owns the LED state.
- Changed USB stdio identification to `PICO RP2350 Kernel Console`, retaining
  USB ID `2e8a:0009`.
- Moved command registration to `main.c`; registration validates command names
  and entry points before the scheduler starts. Boot diagnostics list the
  registered commands and wrap to the visible terminal width.
- Renamed the project and firmware target from `multi` to `rp2350_kernel`.
  Build options now use the `RP2350_KERNEL_` prefix; the console greeting
  also identifies the new project name.
- The former optional demo and its `MULTI_DEMO` option are gone. The old
  `bench`, `heap` and standalone `float` apps are not part of the current
  target.

### Shared memory and documentation

- Added a kernel-managed shared-value dictionary with SVC-backed register,
  publish, read, snapshot and pool-info operations. It supports scalar types,
  strings and byte arrays, packed headers, timestamps, indexes and per-key
  update counts.
- Added process-owned heap allocation and cleanup, mutex reclamation, and
  fault-isolation diagnostics; removed the sticky overflow/fault states.
- Added documentation and formatting conventions for the core sources and
  rewrote the README around the current implementation.

## 1.00 (2026-12-21)

The original snapshot is identified as `MTech MCU Kernel Version 1.00` in
its boot output. The branch is named `v0.1`.

- Supported both RP2040 (Cortex-M0+) and RP2350 (Arm Cortex-M33), with
  separate context-switch implementations.
- Provided a two-core, preemptive round-robin thread scheduler with 32 slots,
  1 ms SysTick scheduling, sleep/yield, mutexes, semaphores and heap-backed
  thread stacks.
- Started a console thread and a blink app at boot; console input used UART0
  with optional USB stdio.
- Included foreground/background app launching, input routing, graceful and
  forced cancellation, and shell commands such as `help`, `run`, `attach`,
  `kill`, `reboot` and `usbboot`.
- Included `top`, `threads`, `status`, `dmesg`, `counter`, `blink`,
  `thread test`, `float`, `bench`, `heap` and an optional demo workload.
- Included kernel messages, heap and stack accounting, and boot diagnostics.
