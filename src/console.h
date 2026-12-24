// The console: the thread that reads what is typed on the serial port, and
// the lock that keeps the output of different threads apart.

#ifndef CONSOLE_H
#define CONSOLE_H // Include guard.

#define CONSOLE_LINE_SIZE 80    // the most characters in one command line
#define CONSOLE_MAX_ARGS 8      // the most words in one, the process's name included
#define CONSOLE_HISTORY_SIZE 25 // Number of recent commands retained in RAM.

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Run the trusted console service and dispatch input to the current foreground process.
 * @param arg Opaque entry argument.
 * @returns None.
 */
void console_thread(void *arg);

/**
 * @brief Acquire the console output lock, draining queued output while waiting.
 * @returns None.
 */
void console_lock(void);

/**
 * @brief Release the console output lock.
 * @returns None.
 */
void console_unlock(void);

/**
 * @brief Queue console output without acquiring the output lock.
 * @param text NUL-terminated text.
 * @returns None.
 */
void console_write(const char *text);

/**
 * @brief Format and queue console output; oversized output is reported explicitly.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void console_printf(const char *format, ...);

#endif
