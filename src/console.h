// The console: the thread that reads what is typed on the serial port, and
// the lock that keeps the output of different threads apart.

#ifndef CONSOLE_H
#define CONSOLE_H

#define CONSOLE_LINE_SIZE 80 // the most characters in one command line
#define CONSOLE_MAX_ARGS 8 // the most words in one, the process's name included

#include <stdbool.h>
#include <stdint.h>

// The trusted console service. Started at boot; it ignores arg.
//
// It shows a prompt and lets the user type a line and correct it. On Enter
// it splits the line into words and gives them to process_command() to run.
// While a process is running in the foreground the keys go to that process instead,
// and the prompt comes back when the process has ended.
void console_thread(void *arg);

// Printing. Two threads printing at the same time would mix their text, so
// a thread takes the console lock, prints, and gives the lock up again.
// console_write() and console_printf() do not take the lock themselves, so
// that a thread can print several lines as one block.
//
// The console thread holds the lock all the time it is dealing with a key.
// That includes running a shell process such as `run` or `kill`, which is why
// those print without taking it.
//
// console_printf() prints at most 159 characters at a time.
void console_lock(void);
void console_unlock(void);
void console_write(const char *text);
void console_printf(const char *format, ...);
bool parse_int(const char *text, uint32_t *id);

#endif
