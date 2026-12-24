#ifndef PROCESS_H
#define PROCESS_H // Include guard.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "console.h"
#include "kernel.h"

/**
 * @brief Arguments and optional session for a process or direct shell invocation.
 */
struct process_context
{
    int argc;                        // Number of arguments, including the command name.
    char **argv;                     // Argument vector for the invocation.
    struct process_session *session; // NULL when the console thread is running a shell process directly
};

typedef int (*process_main_t)(int argc, char **argv);

/**
 * @brief Registered application descriptor and lifecycle hooks.
 */
struct process
{
    const char *name;      // Name copied or referenced by this object.
    const char *help;      // Help.
    const char *usage;     // Usage.
    size_t stack_size;     // Stack size in bytes.
    bool shell;            // runs directly in the console, e.g. run and kill
    bool singleton;        // at most one live process for this process
    process_main_t entry;  // Function executed when the process or thread starts.
    void (*cleanup)(void); // called when entry returns, not after forced kill
};

/**
 * @brief Install the boot-time command registry in display order.
 * @param apps Array of command descriptors; it must remain valid for the firmware lifetime.
 * @param count Number of descriptors in the array.
 * @returns True when registration succeeds before the scheduler starts.
 */
bool process_register(const struct process *const *apps, size_t count);

/**
 * @brief Dispatch a console command to a shell or foreground process.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_command(int argc, char **argv);

/**
 * @brief Route a key to the foreground process or handle cancellation and detachment.
 * @param character Input character or key code.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_input(int character);

/**
 * @brief Reclaim completed sessions and restore the console prompt as needed.
 * @returns None.
 */
void process_poll(void);

/**
 * @brief Return whether a process currently owns foreground input.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_foreground_running(void);

/**
 * @brief Bring a background process to the foreground.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_attach(uint32_t id);

/**
 * @brief List all active command names and their help text.
 * @returns None.
 */
void process_help(void);

/**
 * @brief Describe a registered command and print its usage.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_describe(const char *name);

/**
 * @brief Check whether a command has an executable entry.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_known(const char *name);

/**
 * @brief Check whether a command runs directly in the console.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_shell(const char *name);

/**
 * @brief Return a command name in registry order, or NULL after the last command.
 * @param index Zero-based index.
 * @returns Matching pointer, or NULL when unavailable.
 */
const char *process_name_at(unsigned index);

/**
 * @brief Invoke a registered entry in the calling process without allocating another PID.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param result Optional destination for an invocation result.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_invoke(const char *name, int argc, char **argv, int *result);

/**
 * @brief Launch a registered process with its default stack size.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param foreground Whether to give foreground ownership.
 * @param from_console Whether the caller is the console and may print failures.
 * @returns Result of the operation.
 */
uint32_t process_launch(const char *name, int argc, char **argv, bool foreground, bool from_console);

/**
 * @brief Launch a process with copied arguments and an optional stack override.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param foreground Whether to give foreground ownership.
 * @param from_console Whether the caller is the console and may print failures.
 * @param stack_size Stack size in bytes.
 * @returns Result of the operation.
 */
uint32_t process_launch_sized(const char *name, int argc, char **argv, bool foreground, bool from_console, size_t stack_size);

/**
 * @brief Consume an optional leading --stack argument and validate its size.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param stack_size Stack size in bytes.
 * @returns Number of consumed arguments, zero when absent, or -1 when invalid.
 */
int process_stack_args(int argc, char **argv, size_t *stack_size);

/**
 * @brief Format process arguments for logs or console output.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param text NUL-terminated text.
 * @param size Size in bytes.
 * @returns None.
 */
void process_format_args(int argc, char **argv, char *text, size_t size);

/**
 * @brief Copy the original command line of an active process.
 * @param id Object or scheduler identifier.
 * @param text NUL-terminated text.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_command_line(uint32_t id, char *text, size_t size);

/**
 * @brief Parse a nonnegative decimal integer with overflow checking.
 * @param text NUL-terminated text.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_parse_int(const char *text, uint32_t *id);

/**
 * @brief Print text when the calling process is visible or runs in the console.
 * @param text NUL-terminated text.
 * @returns None.
 */
void process_print(const char *text);

/**
 * @brief Check foreground visibility and optionally return its generation.
 * @param generation Optional visibility generation output.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_visible(uint32_t *generation);

/**
 * @brief Format and print process output only when it is visible.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void process_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));

/**
 * @brief Write a kernel message under the current process or shell command name.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void process_message(enum severity severity, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * @brief Begin a nested, atomic foreground output block.
 * @returns None.
 */
void process_print_begin(void);

/**
 * @brief End one nested foreground output block.
 * @returns None.
 */
void process_print_end(void);

/**
 * @brief Read a queued foreground key, or report empty or overflowed input.
 * @returns Key code, -1 when empty, or -2 when input overflowed.
 */
int process_getchar(void);

/**
 * @brief Sleep in the scheduler without busy-waiting in the SDK.
 * @param milliseconds Milliseconds supplied by the caller.
 * @returns None.
 */
void process_sleep(uint32_t milliseconds);

/**
 * @brief Return the current app session ID, or zero for shell context.
 * @returns Current app session ID, or zero in direct shell context.
 */
uint32_t process_id(void);

/**
 * @brief Check whether an ID identifies a kernel idle thread.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_is_idle(uint32_t id);

extern const struct process app_help;    // App help.
extern const struct process app_run;     // App run.
extern const struct process app_attach;  // App attach.
extern const struct process app_kill;    // App kill.
extern const struct process app_counter; // App counter.
extern const struct process app_top;     // App top.
extern const struct process app_blink;   // App blink.
extern const struct process app_reboot;  // App reboot.
extern const struct process app_usbboot; // App usbboot.
extern const struct process app_thread;  // App thread.
extern const struct process app_dmesg;   // App dmesg.
extern const struct process app_test;    // App test.
extern const struct process app_shared;  // App shared.
extern const struct process app_startup; // App startup.
extern const struct process app_watch;   // App watch.

#endif
