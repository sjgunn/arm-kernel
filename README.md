# multi

A small multi-threading kernel for the Raspberry Pi Pico (RP2040, Arm
Cortex-M0+) and Pico 2 (RP2350, Arm Cortex-M33), written to be read.

**Stage 4 (current):** threads share both cores. Each core has a timer
interrupt (SysTick) that fires every millisecond and moves that core on to
the next ready thread, so no thread can keep a core to itself (preemptive
round-robin scheduling). A thread runs on whichever core picks it up, and can
move between cores from one time slice to the next. Threads can sleep, can
be created at any time and can end; a core with nothing to run halts until
it is needed. Each thread's stack comes from the heap, at a size chosen when
the thread is created. Mutexes let threads share data safely, and semaphores
let interrupt handlers wake threads.

How the two cores share the kernel:

- **One lock:** all of the kernel's data is guarded by a single spinlock.
  Whichever core is inside the kernel holds it, briefly, with its interrupts
  off.
- **One flag per thread:** `on_core` is set while a core is running a thread
  or still saving its registers. The other core will not run that thread, or
  reuse its slot, until the flag clears.
- **One clock:** only core 0's tick advances the time and wakes sleepers.
- **Nudging an idle core:** when a thread becomes ready, an idle core is
  woken at once instead of waiting for its next tick.

## Source layout

| File | Role |
|---|---|
| [src/main.c](src/main.c) | Starts the console and blink threads; contains the optional demo |
| [src/console.c](src/console.c) | The console thread (reads the UART, edits the command line, hands it to the apps) and the lock that all output is printed under |
| [src/apps/apps.c](src/apps/apps.c) | App registry, foreground/background launch, input routing and cleanup |
| [src/apps/help.c](src/apps/help.c), [src/apps/run.c](src/apps/run.c), [src/apps/attach.c](src/apps/attach.c), [src/apps/kill.c](src/apps/kill.c) | Shell apps: list the apps, start an app in the background, bring one to the foreground, stop a thread |
| [src/apps/counter.c](src/apps/counter.c) | Example foreground/background app |
| [src/apps/float.c](src/apps/float.c), [src/apps/float_hw.S](src/apps/float_hw.S) | Floating-point arithmetic and RP2350 FPU context-switch test |
| [src/apps/bench.c](src/apps/bench.c) | Timed integer, floating-point and prime benchmarks |
| [src/apps/top.c](src/apps/top.c) | Linux-like task manager and one-shot snapshot renderer |
| [src/apps/dmesg.c](src/apps/dmesg.c) | Prints the kernel's message buffer |
| [src/apps/blink.c](src/apps/blink.c) | On-board LED app; one instance at a time |
| [src/kernel.h](src/kernel.h) | Public API: `thread_create`, `thread_create_sized`, `thread_kill`, `thread_exit`, `thread_sleep`, `thread_yield`, `kernel_mutex_lock`, `kernel_mutex_unlock`, `kernel_semaphore_wait`, `kernel_semaphore_signal`, `kernel_malloc`, `kernel_free`, `kernel_thread_info`, `kernel_heap_info`, `kernel_message`, `kernel_messagev`, `kernel_message_text`, `kernel_message_read`, `kernel_start` |
| [src/kernel.c](src/kernel.c) | Thread table, thread states, round-robin scheduler, tick handling, mutexes, semaphores, counted heap, thread stacks, processor-time and stack accounting, idle threads (portable C) |
| [src/arch.h](src/arch.h) | Interface between the kernel and the CPU-specific code |
| [src/arch_cortex_m.c](src/arch_cortex_m.c) | Initial stack frame, starting both cores, SysTick set-up and handler, requesting a switch, the kernel lock (shared by both chips) |
| [src/switch_cortex_m33.S](src/switch_cortex_m33.S) | The context switch itself (PendSV handler) for the RP2350 |
| [src/switch_cortex_m0plus.S](src/switch_cortex_m0plus.S) | The same context switch for the RP2040, which also saves that chip's hardware divider |

A good reading order is `main.c`, `kernel.c`, `arch_cortex_m.c`, then
`switch_cortex_m33.S`, which is the shorter of the two switch files.

## Build

Needs the pico-sdk (with `PICO_SDK_PATH` set), `arm-none-eabi-gcc`, CMake and
Ninja. Use a separate build folder for each board:

```
# Pico (RP2040)
cmake -S . -B build-pico -G Ninja -DPICO_BOARD=pico
cmake --build build-pico

# Pico 2 (RP2350)
cmake -S . -B build-pico2 -G Ninja -DPICO_BOARD=pico2
cmake --build build-pico2
```

The existing `build-pico2` folder uses Unix Makefiles; omit `-G Ninja` when
reconfiguring that folder, or use a separate folder for a new generator.

Both expect the LED on GPIO 25. The W versions of either board wire the LED
differently, so `blink` reports that there is no GPIO LED on those boards.

The RP2040 build defaults to 400 MHz (12 MHz crystal, system PLL VCO
1200 MHz, post-dividers 3 and 1), outside Raspberry Pi's published 133 MHz
rating. The SDK raises the RP2040 core voltage to its 1.30 V maximum; this
does not guarantee stability on a particular chip. Flash runs at 50 MHz
(divider 8). The RP2350 build defaults to 400 MHz (12 MHz crystal, system PLL
reference divider 1, VCO 1200 MHz, post-dividers 3 and 1), outside the SDK's
150 MHz default. The SDK raises the RP2350 core voltage to 1.30 V if it is
lower; this does not guarantee stability on a particular chip. Flash runs at
50 MHz (divider 8). The USB PLL stays at 48 MHz. `top` reports the configured
system clock.

To select another RP2350 speed without changing the source, configure with
`-DMULTI_RP2350_CLOCK_MHZ=350`, `=250` or `=150` (stock). The 350 MHz setup
uses a 1050 MHz VCO, reference divider 2, post-dividers 3 and 1, and flash
divider 7 (50 MHz). The 250 MHz setup uses a 1500 MHz VCO, post-dividers 6
and 1, and flash divider 5 (50 MHz). For the
RP2040, `-DMULTI_RP2040_400MHZ=OFF` selects 133 MHz. Use separate build
folders for recovery images if needed.

## Console

By default `main()` starts the `console` and `blink` threads. The console reads UART0 at
1000000 baud, 8N1: GP0 is TX and GP1 is RX. Set your serial terminal to
1000000 baud (1 Mbit/s); use `-DMULTI_CONSOLE_BAUD=115200` when configuring
for a 115200-baud adapter. Connect a 3.3 V UART adapter (cross TX/RX and
connect ground); a normal PC RS-232 voltage is not suitable. USB stdio is off
by default; use `-DMULTI_CONSOLE_USB=ON` when configuring if you want both
outputs.

```
help             list the apps
status           ticks and switches per core
threads          task-manager snapshot
top              live task manager (q or Ctrl-C stops it)
heap             heap and thread-stack use
heap test        progressively consume heap for 20 s, then free it
echo text        print text
counter [ms] [n] count every ms (default 1000); n=0 means forever
thread test      fill free slots with sine-wave CPU load for 20 s; leaves one free
float [rounds]   test floating-point context switching (default 100 rounds)
bench [test]     integer 3 s, float 3 s, primes 5 s; test: integer|float|primes
blink [ms]       toggle the on-board LED (default 250 ms)
reboot           reboot and run the flashed firmware
usbboot          reboot into BOOTSEL USB drive mode
dmesg            show the kernel's messages, oldest first
run <app> [args] start an app in the background and print its ID
attach <tid>     bring a background app to the foreground; Ctrl-C detaches
kill <id>        request a graceful stop by ID
kill -9 <id>     force-stop an app by ID
help <app>       show an app's usage and configured stack size
```

Commands are case-sensitive; arguments are separated by spaces or tabs.
Enter submits a command; backspace and delete edit it. The console thread,
including the line editing, is in `src/console.c`.
Use `counter` to run an app in the foreground: it owns console input until
it exits, you press `q`, or you press Ctrl-C. While it runs, `?` or `help`
shows its help, `p` pauses or
resumes it and `r` resets it. `run counter 250` instead
starts it in the background and returns to the prompt; `kill <id>` stops it.
A background app is given no keys, and what it prints is not shown.
`attach <tid>` brings it to the foreground: from then on its output is shown
and it gets the keys, exactly as if it had been started there. Ctrl-C
detaches it again and leaves it running.
`dmesg` prints the kernel's message buffer: the time in seconds since the
kernel started (green), the category in orange, and the text in the severity's color.
Normal is the terminal's default; warning is yellow, error is red, and critical
is bold bright red. The severity is not printed as a word.
Anything can add a message with `kernel_message("heap", SEVERITY_WARNING,
"only %lu bytes left", (unsigned long)bytes)`; the severities are
`SEVERITY_NORMAL`, `SEVERITY_WARNING`, `SEVERITY_ERROR` and `SEVERITY_CRITICAL`.
An app can call `app_message(context, SEVERITY_WARNING, "tid %lu", (unsigned long)id)`
to log under its own name, including in the background. Use `kernel_message_text()`
for plain text from interrupt handlers or a very small stack: it does not format.
The buffer is a ring of
`DMESG_RING_BUFFER_SIZE` bytes in `src/kernel.c`, with the messages packed
end to end; when it is full the oldest are overwritten.
At boot it reports the chip, architecture and FPU, board and serial, SRAM
(including 8 KiB of scratch RAM), flash capacity and firmware size, heap and
thread-stack settings, console transport, and the watchdog reset reason and
all eight scratch registers. Scratch registers 4-7 are reserved by the Pico
SDK; the values are read and displayed, not changed.
Running `counter` without arguments also prints its help before counting.
`thread test` tries to start a worker in every available thread slot except
one, reserved for `top` or another app. The console and test app keep their
own slots. The workers run for 20 seconds:
four 5-second sine waves, from 0% to 100% and back, sampled in 100 ms windows.
Each worker is offset evenly across the 5-second cycle, so they peak at
different times rather than all together. The offsets are rounded to 100 ms.
Use `run thread test` to keep the prompt, then `top` to watch the load.
Graceful cancellation stops the workers too; use `kill -9` only to force it.
`float` (or `float test`) starts three workers, each with a different pattern
in `s0`–`s31` and a different FPSCR rounding mode and sticky exception flag.
They explicitly yield while that state is live and compare it after resuming.
Each round also checks 200 exact sums per worker. The default is 100 rounds;
`float 1000` runs longer. It needs three free thread slots and reports `PASS`,
`FAIL` (with the first mismatched register or FPSCR), or `STOPPED`. On the
RP2040 it checks arithmetic only, since that chip has no hardware FPU.
`bench` runs three single-thread tests in order: adding 1 to an integer for
3 seconds, adding 1.0f to a float for 3 seconds, and counting primes from 2
upward for 5 seconds. It prints operations and operations/second, or the prime
count and rate plus the last candidate and last prime. The float accumulator
is reset every 1024 additions so it stays exact. The prime search tests 2 and
odd candidates using trial division. `bench integer`, `bench float` and
`bench primes` run just one phase. `q` or Ctrl-C stops the benchmark; results
are also logged to `dmesg` so `run bench` can be used in the background.
Elapsed time is wall time, including scheduler/interrupt overhead; stop other
workloads for more comparable results.
`heap test` progressively consumes the heap over 20 seconds, then frees it
all. It reserves 16 KiB for the console, `top`, and other tasks; if memory
is fragmented it reports what it actually held. Use `run heap test` to keep
the prompt and start `top` to watch the memory bar. Graceful cancellation
also frees everything; forced termination does not.
`blink` uses one-shot hardware alarms; it re-arms after each tick. A graceful
stop cancels the pending alarm and turns the LED off. After a forced stop at
most one alarm remains pending; the next launch safely reclaims the LED.
`reboot` resets the board and starts the flashed firmware again. `usbboot`
enters BOOTSEL mode: the Pico appears as a USB drive for flashing a UF2. The
board must be connected to a USB host; `usbboot` does not switch UART stdio
on or require USB serial to have been enabled. Neither command takes arguments.
Existing shell commands can also be run in the background (for example
`run echo hello`). The console thread and idle threads cannot be killed.
`top` refreshes every second in the foreground; `top 500` refreshes every
half second. `run top` runs in the background and shows nothing until you
`attach` to it; use `kill <id>` to stop it. Its RAM bar is based on the
chip's full SRAM (264 KiB on Pico, 520 KiB on Pico 2), including scratch
RAM. It shows fixed RAM and the `dmesg` ring inside that fixed RAM separately,
so the ring is counted once. The heap and its thread stacks are also shown.
The bars and table frame use ANSI colors and terminal glyphs (CP437 178/176): green for running
threads and light load, yellow for warnings, red for errors or high load, and
cyan for the frame. `top` keeps its snapshot on its own 4096-byte stack.
The static frame is drawn once and refreshed after detach/attach; only changing
lines are sent on later refreshes. A background `top` does not sample the
kernel until it is brought to the foreground.

```
╔═══════════╦══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╗
│ 000:12:34 ║ 5 / 34 threads, 2x Cortex-M0+ @ 400 MHz, serial: E660C0D1C7921E28                                                ║
╠═══════════╩══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╣

║ CPU ▓▓▓▓▓▓▓▓▓▓▓▓▓░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░  27%                                                                  ║
║ C0  ▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓░░░░░░░░░░░░░░░░░░░░░░░░░  50%                                                                  ║
║ C1  ▓▓░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░   4%                                                                  ║
║ RAM ▓▓▓▓▓▓▓▓▓▓▓▓░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░  25%  67384 / 270336 [     0]                                         ║

╠════════╤══════════╤═══╤══════╤══════╤═════════════╤═════════════╤════════╤═══════════════════════════════════════════════════╣
║ PID    │ STATE    │ C │ CPU  │ WAIT │ CPU TIME    │ STACK       │ HEAP   │ COMMAND                                           ║
╟────────┼──────────┼───┼──────┼──────┼─────────────┼─────────────┼────────┼───────────────────────────────────────────────────╢
║      1 │ running  │ 0 │   1% │   0% │      2.105s │   828/ 2048 │      0 │ console                                           ║
║      5 │ sleeping │ 1 │   0% │   0% │      0.031s │   156/ 2048 │      0 │ counter 250                                       ║
╚════════╧══════════╧═══╧══════╧══════╧═════════════╧═════════════╧════════╧═══════════════════════════════════════════════════╝
```

The figures are illustrative. The second line is the chip, the board the
firmware was built for, the cores and their clock, and the board's own serial
number. `kill <id>` requests a graceful stop. It sets a flag and wakes sleeping or
blocked threads; the app must observe it and return to run its cleanup hook.
The built-in `counter` and `top` do so. If an app ignores the request, use
`kill -9 <id>` to force it at its next context switch. A foreground app can
also be forced with a second `q` or Ctrl-C. Forced termination does not call
cleanup hooks or release application mutexes or heap memory. The kernel
defers a forced kill during its own heap operations so allocator bookkeeping
is not interrupted.
An overflowed thread can now be removed with `kill`; its stack is quarantined
(not returned to the allocator) because it might have damaged heap metadata.
The heap report shows quarantined bytes; reboot if an actual overflow crossed
the stack boundary and the heap may be damaged.

Stack sizes are configured in `src/apps/`: each `struct app` has a
`stack_size`; zero uses `KERNEL_STACK_SIZE`. `counter` defaults to 2048
bytes. Override it for a launch with `counter --stack 4096` or
`run --stack 4096 counter 100 10` (128–65536 bytes).

New apps live in `src/apps/`; add an entry to `apps[]` in `src/apps/apps.c`.
An app receives an `app_context`, and can use `app_printf`, `app_getchar`
(-1 means no input; -2 means its input buffer overflowed), and `app_sleep`.
An app has no dealings with the console itself. Only a foreground app
receives input, and only what a foreground app prints is shown: in the
background `app_getchar` has nothing and `app_printf` output is thrown away.
To print several lines as one block, as `top` does for each frame, put them
between `app_print_begin` and `app_print_end`. `q` and Ctrl-C are reserved
for stopping a foreground app, or detaching an attached one. `help`, `run`,
`attach` and `kill` are shell apps and run directly in the console. To add a simple shell command, write it the same way: an app with
`.shell = true`.
Apps that need cleanup should check `app_cancelled()` in their loops and
return normally; an optional `cleanup` hook in `struct app` runs when the
entry returns. Use `kernel_semaphore_wait_cancelable()` or
`kernel_mutex_lock_cancelable()` when a wait itself must be interruptible.

The old demo is opt-in: configure with `-DMULTI_DEMO=ON` to start it again.
It adds `monitor on|off`;
automatic reports pause when you begin typing, and `monitor on` resumes them.
The floating-point part of the commented demo is available independently as
the `float` app, without enabling the demo.
The console parser can be tested without a board:

```
cc -std=c11 -Wall -Wextra -Werror -I tests/stubs tests/console_test.c -o /tmp/multi-console-test
/tmp/multi-console-test
printf '#include "kernel.h"\nextern inline const char *thread_state_name(const struct thread_info *thread);\n' > /tmp/multi-state.c
cc -std=c11 -Wall -Wextra -I src tests/apps_test.c /tmp/multi-state.c src/console.c $(find src/apps -maxdepth 1 -name '*.c' ! -name '*_hw.c' | sort) -o /tmp/multi-apps-test
/tmp/multi-apps-test
cc -std=c11 -Wall -Wextra -Werror -I tests/stubs -DARCH_THREAD_STACK_LIMIT_OFFSET=8 tests/kernel_kill_test.c -o /tmp/multi-kill-test
/tmp/multi-kill-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/thread_test.c -o /tmp/multi-thread-test
/tmp/multi-thread-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/float_test.c -o /tmp/multi-float-test
/tmp/multi-float-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/bench_test.c -o /tmp/multi-bench-test
/tmp/multi-bench-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/heap_test.c -o /tmp/multi-heap-test
/tmp/multi-heap-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/foreground_test.c -o /tmp/multi-foreground-test
/tmp/multi-foreground-test
cc -std=c11 -Wall -Wextra -Werror -I tests/stubs -DARCH_THREAD_STACK_LIMIT_OFFSET=8 tests/message_test.c -o /tmp/multi-message-test
/tmp/multi-message-test
cc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections -I tests/stubs tests/boot_test.c -o /tmp/multi-boot-test
/tmp/multi-boot-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/dmesg_test.c -o /tmp/multi-dmesg-test
/tmp/multi-dmesg-test
cc -std=c11 -Wall -Wextra -Werror -I src tests/top_test.c -o /tmp/multi-top-test
/tmp/multi-top-test
cc -std=c11 -Wall -Wextra -Werror -I tests/stubs -DARCH_THREAD_STACK_LIMIT_OFFSET=8 tests/scheduler_wait_test.c -o /tmp/multi-scheduler-wait-test
/tmp/multi-scheduler-wait-test
```

## Flash

Hold BOOTSEL while plugging the board in, then copy `multi.uf2` from that
board's build folder onto the drive that appears.

## Optional demo output

Configure with `-DMULTI_DEMO=ON` to start this workload alongside the console.

- `blink` starts by default, independently of the demo, and changes the on-board LED every
  250 ms. Each change is a hardware alarm signalling a semaphore and the
  `blink` thread waking to act on it.
- On the USB serial port (and UART0 on GP0/GP1, 1000000 baud by default), once a second:
  a report line with each core's load. Use `top` for the live task table or
  `threads` for a single snapshot; the optional demo no longer prints it.
- Every 5 seconds `report` starts a round of five threads, which do their
  work and end:
  - two `count` threads each add 500000 to two shared counters, one guarded
    by a mutex and one not;
  - two `float` threads each check repeatedly that their float arithmetic
    has not been disturbed by the other threads. On the RP2350 they also
    check their floating-point registers; the RP2040 has none, does float
    arithmetic in software, and so makes fewer checks;
  - one `heap` thread takes eight 1000-byte blocks from the heap one at a
    time, checks that nothing else has written to them, and gives them back.

  When a round has finished, `report` prints the results.

  ```
  report: 7 s, core 0 100% busy, core 1 97% busy
  report: 9 s, core 0 0% busy, core 1 1% busy
    round 1: expected 1000000, with mutex 1000000, without mutex 996651
    round 1: float checks failed: 0 of 1200
    round 1: heap blocks damaged: 0 of 8
  ```

  All the figures are illustrative and will differ. On the RP2350 the float
  line reads `0 of 40200`.

The bars in `top`:

- **CPU:** the average busy percentage across both cores, from 0 to 100%.
- **C0, C1:** how busy each core was since the previous table: the
  share of its ticks that did not find it idle.
- **Mem:** how much of the heap is in use: what threads have asked
  `kernel_malloc()` for, plus thread stacks. Each block really costs a
  little more, for bookkeeping. The figures after it are bytes in use, the
  heap's total size, and how much of the use is thread stacks. A thread's
  stack is given back shortly after the thread ends, the next time any
  thread asks the kernel about memory. The `heap` command also gives the
  highest the use has ever been.

The table's columns:

- **TID:** a number unique to that thread. A later thread never gets the
  same one, even when it reuses the slot.
- **STATE:** `running` if a core is running it at that instant, otherwise
  `ready` (waiting for a core), `sleeping` or `blocked` (waiting for a
  mutex or a semaphore). `top` or `console` normally shows as running while
  taking the snapshot. `cancel` means it has been asked to stop, `exiting`
  that it has been killed and is leaving its core, and `overflow` that the
  kernel has stopped it for good because it reached the end of its stack;
  see below.
- **CORE:** the core a running thread is on, or the one any other thread ran
  on last. `-` means it has not run yet.
- **%CPU:** the share of one core's time the thread took since the previous
  table. No row can exceed 100%. Across all rows it adds up to about 200%,
  one hundred per core, or to less in a second when threads have ended,
  because a thread that has gone is no longer listed.
- **TOTAL:** the processor time the thread has used since it was created.
- **STACK:** the most stack the thread has ever used, out of what it was
  given. A figure near the limit means the stack is too small. Use it to
  choose sizes for `thread_create_sized()`: run the thread, read its peak,
  and leave a margin.
- **HEAP:** the bytes the thread holds from `kernel_malloc()`. Memory is
  charged to the thread that asked for it until it is freed, by any thread.
  If the rows add up to less than the memory in use without the stacks, a
  thread has ended without freeing its memory.
- **COMMAND:** what an app was started with, arguments included. Threads
  that are not apps show their name. The command name is normal and its
  arguments are dim. The 128-column table leaves 45 characters for this
  field; longer lines end in `...`.
- **WAIT:** percentage of cumulative ready-queue wait divided by time since the thread
  was created. Sleeping and blocked time (including waiting for an interrupt)
  is not added to the wait, but it does count in the time since creation.
  A thread with no elapsed time shows `0%`; idle threads show `-`.
- **idle0, idle1:** each core's idle thread. Their share is that core's
  spare capacity.

What this shows:

- **The mutex works:** the "with mutex" total equals the expected total
  every round. The "without mutex" total is almost always lower, because
  additions are lost when the timer switches threads in the middle of one.
- **Float is safe across threads:** "float checks failed" stays at 0. On
  the RP2350 any other number means the context switch let one thread's
  floating-point registers leak into another's. On the RP2040 it would mean
  the software float routines are disturbed by being switched mid-way.
- **Both cores run threads:** during a round both cores are busy, and a
  round finishes sooner than it did on one core. `core 1 not started` would
  mean core 1 never made its first context switch.
- **Sleeping works:** between rounds both cores are almost entirely idle,
  although `blink` and `report` are both alive.
- **Preemption works:** the `count` and `float` threads never sleep or
  yield, yet the LED keeps blinking and the report keeps printing while
  they run.
- **An interrupt can wake a thread:** the LED blinks, and `blink` shows as
  `blocked` between blinks, waiting for its semaphore.
- **Stacks come and go:** the "thread stacks" figure rises by 3584 when a
  round starts and falls back when its threads have ended.
- **The heap is safe to share:** "heap blocks damaged" stays at 0, and
  after each round the heap line returns to what `blink` and `report` hold.
  The task manager's working data belongs to `top` or the `threads` command,
  not to `report`.
- **Slots are reused:** each round's threads get new ids, which climb
  without limit, while the number of threads that can exist at once
  (`KERNEL_MAX_THREADS`) stays fixed.

## Limits of this stage

- All threads are equal: there are no priorities, and each ready thread gets
  one tick (`KERNEL_TICK_MS`) at a time.
- A thread can be interrupted between any two instructions, and two threads
  can run at the same instant on different cores, so data shared between
  threads must be guarded by a mutex.
- A thread cannot be tied to one core. Hardware that exists once per core
  and holds state between instructions is only safe to use from a thread if
  the context switch saves it. The switch saves the CPU registers, the
  RP2350's floating-point registers and the RP2040's hardware divider.
- The only kernel call an interrupt handler may make is
  `kernel_semaphore_signal()`. Everything else is for threads.
- A thread must unlock every mutex it holds before it ends, and must not
  lock one it already holds. Mutexes cannot be used in interrupt handlers,
  and locking has no timeout.
- Two threads that lock the same two mutexes in opposite orders can each end
  up waiting for the other for ever (deadlock). Always lock in one order.
- Wait with `thread_sleep()`, not the pico-sdk's `sleep_ms()`. The kernel
  cannot tell an SDK wait from real work, so the thread stays busy.
- On the RP2350, do not use double-precision maths in threads. The pico-sdk
  does it on that chip's double coprocessor, of which there is one per core
  and whose state is not saved by the switch. A thread moved to the other
  core part-way through a calculation gets a wrong answer.
- Stack overflow is caught late on the RP2040. See "Stack overflow" below.
- Threads must take heap memory with `kernel_malloc()`, not `malloc()`. A
  thread that ends without freeing its memory leaves it allocated.
- Up to `KERNEL_MAX_THREADS` threads can exist at once. A thread's stack
  size is fixed when it is created and cannot grow. `thread_create()` gives
  it `KERNEL_STACK_SIZE` bytes; both are set in `kernel.h`.
- Creating a thread fails, returning false, if the heap cannot supply its
  stack or every thread slot is in use.
- A thread woken by a semaphore runs when a core is free: at once if one is
  idle, otherwise when its turn comes round, which can take a few ticks.
  There are no priorities to let it jump the queue.
- Nothing can wait for a thread to end or collect a result from it.

## Stack overflow

Each thread's stack is a fixed size. A thread that needs more runs off the
end and writes into whatever memory lies below, usually another thread's
stack.

- **What the kernel does:** every time a thread is switched out, it checks
  that the lowest 16 bytes of the thread's stack are untouched and that its
  saved stack pointer is still inside the stack. A thread that fails is
  never run again, its slot is never reused, and the task manager shows it
  as `overflow`.
- **What that does not do:** it cannot stop the overflow happening. The
  check runs at the thread's next switch, at most one tick later, and by
  then the thread may already have written below its stack. Stacks are heap
  blocks, so what lies there is the heap's own bookkeeping or another block,
  and later allocations may misbehave. Treat an
  `overflow` row as a bug to fix by giving that thread a bigger stack, not
  as something the system has recovered from.
- **On the RP2350** the CPU has a stack-limit register, which the context
  switch sets for each thread. There the CPU faults at the moment of the
  overflow, before any damage, and the board halts.
- **A stopped thread keeps what it held:** any mutex it had locked stays
  locked, and any heap memory stays allocated.
- **If the stopped thread is the one printing,** the output simply stops,
  while the LED carries on.

To see the check work, set `DEMO_STACK_OVERFLOW` to 1 in `src/main.c`.
Twelve seconds in, `report` starts a thread named `deep` that trips the
check on purpose, harmlessly, by writing to the lowest byte of its own
stack. It should then stay in the table as `overflow`, with its stack shown
as full, for as long as the board runs.

## Not built yet

### Sleeping for less than a tick

`thread_sleep()` counts whole ticks, so the shortest sleep ends at the next
tick, between 0 and 1 ms away. Milliseconds were judged enough when this was
written (December 2026). The reasoning is recorded here so that the feature
can be added later without rediscovering it.

- **Why the tick is not enough:** a sleeping thread is only ever woken by
  `kernel_tick()`, which runs once per `KERNEL_TICK_MS`.
- **Intended mechanism:** a one-shot hardware timer alarm set to the earliest
  sleeper's deadline. Its interrupt does what the tick does for sleepers:
  marks the threads that are due as ready, requests a switch, and re-arms
  itself for the next deadline. The tick stays, for time slicing only.
- **What it touches:** the `wake_tick` field (becomes a time in
  microseconds), `thread_sleep()` (gains a microsecond version and arms the
  alarm), and the wake loop in `kernel_tick()` (moves to the alarm's
  handler). All three are in `kernel.c`. The CPU layer gains "time now" and
  "set alarm". Nothing else in the kernel knows how sleeping works.
- **It needs priorities to be worth having:** a woken thread is only marked
  ready and then waits its turn in the round-robin. With several busy
  threads it can start milliseconds late however precisely it was woken.
  Without priorities, microsecond sleep is only accurate when the CPU is
  otherwise idle.
- **Simpler alternatives:** for a short pause inside a thread, the pico-sdk's
  `busy_wait_us()` works today; the thread keeps the CPU while it waits and
  can still be switched out part-way. Shortening the tick also works, but it
  shortens every thread's time slice and adds switching overhead.
- **Do not use** the pico-sdk's `sleep_us()` or `sleep_ms()` for this, for
  the reason given under Limits above.
