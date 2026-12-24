# rp2350_kernel

A small, readable process kernel for the Raspberry Pi Pico 2 (RP2350,
Arm Cortex-M33). The kernel runs privileged; application processes run
unprivileged and have private stacks and heaps. The trusted console starts at
boot and provides UART and optional USB serial access.

RP2040 and RP2350 RISC-V are not supported. The `v0.1` branch is the earlier
snapshot; `main` is the current implementation. See [CHANGELOG.md](CHANGELOG.md)
for the differences between 1.00 and 1.01.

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
| `thread [-n N]` | Run nested workers for 20 seconds, up to available slots |
| `counter [period_ms]` | Periodically publish a counter in shared memory |
| `blink [--alarm] [period_ms]` | Toggle Pico 2 GPIO25; default 250 ms |
| `startup` | List persistent startup entries |
| `dmesg` | Print the kernel message ring, oldest first |
| `reboot` | Reboot the flashed firmware |
| `usbboot` | Enter BOOTSEL USB drive mode |

Enter submits a line. Left/Right and Home/End move the cursor; Backspace and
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
Graceful cancellation is cooperative; apps must observe `process_cancelled()`.
`kernel_load_info()` reports measured idle microseconds per core.

Each arena is allocated on demand and is reusable after the process leaves
its core. The default layout is a 32-byte guard, a fixed stack (2 KiB by
default), and the remaining private heap. The MPU maps flash, the current
stack and heap, and fixed shared RAM; stacks and heaps are non-executable.
The Cortex-M33 `PSPLIM` and stack-fill checks detect stack overflow.
Known process faults are logged and terminate only the affected process.

The GPIO IO/PADS registers and their atomic aliases are mapped as device
memory so native SDK GPIO calls work without an SVC per toggle. The GPIO
coprocessor is enabled on both cores. GPIO pins are shared between apps;
the kernel does not reserve individual pins. The SIO FIFO and spinlocks remain
privileged. `blink` uses GPIO25 on Pico 2; Pico 2 W uses a wireless-chip LED
instead and is not supported by that app.

## Shared values

`shared.h` exposes a kernel-managed dictionary accessed through SVC. Values
have a 25-byte key, timestamp, zero-based index, type, capacity, length,
update count and packed payload. The maximum payload is 256 bytes. Scalars
are little-endian; strings and byte arrays preserve their bytes.

- `shared_register(key, type, max_len)` is idempotent for matching type and capacity.
- `shared_publish(key, value, len)` rejects oversized data and increments the per-key count.
- `shared_read(key, out, capacity)` and `shared_snapshot(index, out, capacity)` retrieve values.
- `shared_count()` and `shared_info()` report pool usage.

Registration and publication are atomic across cores. The pool is separate
from fixed shared RAM used by the console and process registry.

## Startup configuration

`startup` is a shell command; run it directly in the console:

```text
startup
startup add counter 100
startup disable 0
startup enable 0
startup delete 0
```

Indices are zero-based and reused after deletion. New entries are enabled;
up to 16 commands are stored. The final 4 KiB flash sector holds one
configuration, so ordinary firmware updates preserve it. The former
second-last sector is ignored. There is no backup: an interrupted flash
write can lose the configuration. Writes use the SDK two-core flash lockout.
Enabled commands launch in index order; normal apps run in the background
and shell commands run in the console. Launches and arguments are logged
to `dmesg`.

## Hardware alarms

`kernel_alarm_create(period_ms)` creates a repeating, process-owned hardware
alarm; `kernel_alarm_wait(id)` waits for a signal and `kernel_alarm_cancel(id)`
cancels it. The callback only signals a waiter; it never executes application
code in interrupt context. The scheduler still decides when the awakened
thread runs. `blink --alarm 250` demonstrates this; plain `blink 250` uses
the scheduler's tick-based `process_sleep()` instead.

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
