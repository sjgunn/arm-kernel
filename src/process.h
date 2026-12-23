#ifndef PROCESS_H
#define PROCESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "console.h"
#include "kernel.h"

struct process_context
{
    int argc;
    char **argv;
    struct process_session *session; // NULL when the console thread is running a shell process directly
};

typedef int (*process_main_t)(int argc, char **argv);

struct process
{
    const char *name;
    const char *help;
    const char *usage;
    // Bytes of stack for the process's thread; 0 means KERNEL_STACK_SIZE. Allow
    // 1100 for a process that prints: process_printf(), and the formatting and
    // output under it, use most of that. Stack overflow terminates only that
    // process; it cannot write into another process's stack.
    size_t stack_size;
    bool shell; // runs directly in the console, e.g. run and kill
    bool singleton; // at most one live process for this process
    process_main_t entry;
    void (*cleanup)(void); // called when entry returns, not after forced kill
};

// What the console thread calls. It holds the console lock for all of them.
//
// process_command() runs a command line. It returns false, doing nothing, if
// the first word is not the name of a process.
bool process_command(int argc, char **argv);
// process_input() gives a typed character to the foreground process. It returns
// false, doing nothing, if no process is in the foreground. Enter arrives as one
// character, CR or LF: the console drops the LF of a CR LF pair.
bool process_input(int character);
// process_poll() notices the processes whose threads have ended.
void process_poll(void);
bool process_foreground_running(void);
// process_attach() brings a background process to the foreground, as `attach` does.
// It stays there until it ends or Ctrl-C puts it back. Returns false, doing
// nothing, if id is not the thread of a running process.
bool process_attach(uint32_t id);
bool process_exit_code(uint32_t id, int *code);

// List every process, or describe one. Both print with console_write(), so call
// them with the console lock held. process_describe() returns false, printing
// nothing, if there is no process of that name.
void process_help(void);
bool process_describe(const char *name);
bool process_known(const char *name);
bool process_shell(const char *name);
// Registered command names in display order; NULL after the last one.
const char *process_name_at(unsigned index);
// Invoke a registered process entry in the caller's process, without creating
// another PID. Used by watch; shell entries retain shell context.
bool process_invoke(const char *name, int argc, char **argv, int *result);

// Start a process in a thread of its own, and return the thread's ID, or 0 if
// it could not be started. `from_console` says that the caller is the console
// thread, or is being run directly by it: only then is a failure explained on
// the console, and only then may the process be started in the foreground.
uint32_t process_launch(const char *name, int argc, char **argv, bool foreground, bool from_console);
uint32_t process_launch_sized(const char *name, int argc, char **argv, bool foreground, bool from_console, size_t stack_size);
int process_stack_args(int argc, char **argv, size_t *stack_size);
// Format argv[1..] as "args ..." or "no args"; text is truncated if too small.
void process_format_args(int argc, char **argv, char *text, size_t size);

// The command line a running process was started with, for example
// "counter 100 10". Returns false, leaving text alone, if id is not a running
// process. Call it between process_print_begin() and process_print_end(): the console
// lock, held there, also guards the table of running processes.
bool process_command_line(uint32_t id, char *text, size_t size);

// A thread ID as typed: digits only, and not zero. Returns false if text is
// anything else.
bool process_parse_int(const char *text, uint32_t *id);

void process_print(const char *text);
// True if this process's output is shown. The generation changes whenever the
// foreground changes, so a screen process can redraw after detach/attach.
bool process_visible(uint32_t *generation);
// What a process uses to print and to read keys. A process has no dealings with
// the console itself; where these go depends on where the process is.
//
//   foreground  The process was started by its name, or brought there with
//               `attach`. What it prints is shown, and it is given the keys
//               that are typed.
//   background  The process was started with `run`. What it prints is thrown
//               away before formatting or taking the console lock, and it
//               is given no keys.
//
// Helpers infer the current process or shell command; entry points receive
// native-style argc/argv explicitly. process_printf() prints at most
// 383 characters at a time. process_getchar()
// returns the next key, -1 if there is none, or -2 if keys were lost because
// the process was not reading them fast enough.
//
// Everything printed between process_print_begin() and process_print_end() comes out
// as one block: all of it is shown or none of it, and nothing else is printed
// in the middle. Keep the block short, because the console waits for it.
void process_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
// Log to dmesg under this process's name, even when it is in the background.
// For shell processes that run directly in the console, it uses the command name.
void process_message(enum severity severity, const char *format, ...) __attribute__((format(printf, 2, 3)));
void process_print_begin(void);
void process_print_end(void);
int process_getchar(void);
void process_sleep(uint32_t milliseconds);
uint32_t process_id(void);
bool process_is_idle(uint32_t id);

extern const struct process app_help;
extern const struct process app_run;
extern const struct process app_attach;
extern const struct process app_kill;
extern const struct process app_counter;
extern const struct process app_top;
//extern const struct process process_blink;
extern const struct process app_reboot;
extern const struct process app_usbboot;
extern const struct process app_thread;
extern const struct process app_dmesg;
extern const struct process app_test;
extern const struct process app_shared;
extern const struct process app_startup;
extern const struct process app_watch;

#endif
