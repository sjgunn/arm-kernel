#ifndef APPS_H
#define APPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../console.h"
#include "../kernel.h"

struct app_context
{
    int argc;
    char **argv;
    struct app_session *session; // NULL when the console thread is running a shell app directly
};

struct app
{
    const char *name;
    const char *help;
    const char *usage;
    // Bytes of stack for the app's thread; 0 means KERNEL_STACK_SIZE. Allow
    // 1100 for an app that prints: app_printf(), and the formatting and
    // output under it, use most of that. Too small a stack is not caught
    // before the app has written over whatever lies below it in memory.
    size_t stack_size;
    bool shell; // runs directly in the console, e.g. run and kill
    void (*entry)(struct app_context *context);
    void (*cleanup)(struct app_context *context); // called when entry returns, not after forced kill
};

// What the console thread calls. It holds the console lock for all of them.
//
// apps_command() runs a command line. It returns false, doing nothing, if
// the first word is not the name of an app.
bool apps_command(int argc, char **argv);
// apps_input() gives a typed character to the foreground app. It returns
// false, doing nothing, if no app is in the foreground. Enter arrives as one
// character, CR or LF: the console drops the LF of a CR LF pair.
bool apps_input(int character);
// apps_poll() notices the apps whose threads have ended.
void apps_poll(void);
bool apps_foreground_running(void);
// apps_attach() brings a background app to the foreground, as `attach` does.
// It stays there until it ends or Ctrl-C puts it back. Returns false, doing
// nothing, if id is not the thread of a running app.
bool apps_attach(uint32_t id);

// List every app, or describe one. Both print with console_write(), so call
// them with the console lock held. apps_describe() returns false, printing
// nothing, if there is no app of that name.
void apps_help(void);
bool apps_describe(const char *name);

// Start an app in a thread of its own, and return the thread's ID, or 0 if
// it could not be started. `from_console` says that the caller is the console
// thread, or is being run directly by it: only then is a failure explained on
// the console, and only then may the app be started in the foreground.
uint32_t apps_launch(const char *name, int argc, char **argv, bool foreground, bool from_console);
uint32_t apps_launch_sized(const char *name, int argc, char **argv, bool foreground, bool from_console, size_t stack_size);
int apps_stack_args(int argc, char **argv, size_t *stack_size);

// The command line a running app was started with, for example
// "counter 100 10". Returns false, leaving text alone, if id is not a running
// app. Call it between app_print_begin() and app_print_end(): the console
// lock, held there, also guards the table of running apps.
bool apps_command_line(uint32_t id, char *text, size_t size);

// A thread ID as typed: digits only, and not zero. Returns false if text is
// anything else.
bool app_parse_int(const char *text, uint32_t *id);

void app_print(struct app_context *context, const char *text);
// True if this app's output is shown. The generation changes whenever the
// foreground changes, so a screen app can redraw after detach/attach.
bool app_visible(struct app_context *context, uint32_t *generation);
// What an app uses to print and to read keys. An app has no dealings with
// the console itself; where these go depends on where the app is.
//
//   foreground  The app was started by its name, or brought there with
//               `attach`. What it prints is shown, and it is given the keys
//               that are typed.
//   background  The app was started with `run`. What it prints is thrown
//               away, and it is given no keys.
//
// app_printf() prints at most 159 characters at a time. app_getchar()
// returns the next key, -1 if there is none, or -2 if keys were lost because
// the app was not reading them fast enough.
//
// Everything printed between app_print_begin() and app_print_end() comes out
// as one block: all of it is shown or none of it, and nothing else is printed
// in the middle. Keep the block short, because the console waits for it.
void app_printf(struct app_context *context, const char *format, ...);
// Log to dmesg under this app's name, even when it is in the background.
// For shell apps that run directly in the console, it uses the command name.
void app_message(struct app_context *context, enum severity severity, const char *format, ...) __attribute__((format(printf, 3, 4)));
void app_print_begin(struct app_context *context);
void app_print_end(struct app_context *context);
int app_getchar(struct app_context *context);
void app_sleep(struct app_context *context, uint32_t milliseconds);
uint32_t app_id(struct app_context *context);
bool app_kill(uint32_t id);
bool app_cancel(uint32_t id);
bool app_thread_idle(uint32_t id);
bool app_cancelled(struct app_context *context);
bool app_cancel_requested(uint32_t id);

extern const struct app app_help;
extern const struct app app_run;
extern const struct app app_attach;
extern const struct app app_kill_command;
extern const struct app app_counter;
extern const struct app app_top;
extern const struct app app_blink;
extern const struct app app_reboot;
extern const struct app app_usbboot;
extern const struct app app_thread;
extern const struct app app_float;
extern const struct app app_bench;
extern const struct app app_heap;
extern const struct app app_dmesg;

#endif
