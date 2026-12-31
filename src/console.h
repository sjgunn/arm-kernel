// The console: the thread that reads what is typed on the serial port, and
// the lock that keeps the output of different threads apart.

#ifndef CONSOLE_H
#define CONSOLE_H // Include guard.

#define CONSOLE_LINE_SIZE 200   // the most characters in one command line
#define CONSOLE_MAX_ARGS 32     // the most words in one, the process's name included
#define CONSOLE_HISTORY_SIZE 25 // Number of recent commands retained in RAM.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RESET "\x1b[0m"
#define BRIGHT "\x1b[1m"
#define DIM "\x1b[2m"
#define BLACK "\x1b[30m"
#define RED "\x1b[31m"
#define GREEN "\x1b[32m"
#define YELLOW "\x1b[33m"
#define BLUE "\x1b[34m"
#define MAGENTA "\x1b[35m"
#define CYAN "\x1b[36m"
#define WHITE "\x1b[37m"
#define FRAME "\x1b[36m"

/**
 * @brief Run the trusted console service and dispatch input to the current foreground process.
 * @param arg Opaque entry argument.
 * @returns None.
 */
void console_thread(void *arg);

void console_set_usb_callback(void (*callback)(bool connected));

void console_usb_event(bool connected);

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

size_t console_read(char *out, size_t capacity, uint32_t timeout_ms);

bool console_terminal_size(uint32_t timeout_ms, uint16_t *rows, uint16_t *columns);

#endif
