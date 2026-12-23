// The console thread and the console lock: see console.h.

#include "console.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "process.h"
#include "kernel.h"
#include "startup.h"
#include "pico/stdlib.h"

#define IDLE_SLEEP_MS 10 // how long the thread sleeps when no key is waiting

static char line[CONSOLE_LINE_SIZE + 1]; // the command line typed so far
static size_t length; // how many characters are in it
static bool line_too_long; // more was typed than fits, so Enter will throw the line away
static bool after_cr; // the last character received was CR
static int escape; // place in an escape sequence: 0 not in one, 1 after ESC, 2 after ESC [
static bool prompt_shown; // the prompt is on screen, waiting for a command

static struct kernel_mutex *output_mutex(void)
{
    return (struct kernel_mutex *)((uint8_t *)kernel_shared_memory(NULL) - KERNEL_SHARED_RESERVED_SIZE);
}

void console_lock(void)
{
    while (!kernel_mutex_try_lock(output_mutex()))
    {
        kernel_console_drain();
        thread_yield();
    }
}

void console_unlock(void)
{
    kernel_mutex_unlock(output_mutex());
}

void console_write(const char *text)
{
    kernel_console_write(text);
}

void console_printf(const char *format, ...)
{
    char text[160];
    va_list args;
    va_start(args, format);
    int written = vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (written < 0 || (size_t)written >= sizeof text)
    {
        console_write("console: output too long\n");
        return;
    }

    console_write(text);
}

// Cut the line into words where it stands: each space or tab is replaced by
// an end-of-string, and argv is pointed at the start of each word. Returns
// how many words there are, or -1 if there are more than CONSOLE_MAX_ARGS.
static int split_line(char **argv)
{
    int argc = 0;
    char *p = line;
    for (;;)
    {
        while (*p == ' ' || *p == '\t')
        {
            *p++ = '\0';
        }

        if (!*p)
        {
            return argc;
        }

        if (argc == CONSOLE_MAX_ARGS)
        {
            return -1;
        }

        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t')
        {
            p++;
        }
    }
}

static void run_line(void)
{
    char *argv[CONSOLE_MAX_ARGS];
    int argc = split_line(argv);
    if (argc < 0)
    {
        console_printf("too many arguments (max %d)\n", CONSOLE_MAX_ARGS - 1);
    }

    else if (argc > 0 && !process_command(argc, argv))
    {
        console_printf("unknown command: %s (try help)\n", argv[0]);
    }
}

static void enter(void)
{
    console_write("\n");
    if (line_too_long)
    {
        console_write("line too long\n");
    }

    else
    {
        line[length] = '\0';
        run_line();
    }

    length = 0;
    line_too_long = false;
    escape = 0;
    prompt_shown = false;
}

// Arrow keys and the like arrive as an escape sequence: ESC, usually '[',
// then some characters ending in a letter. The console has no use for them.
// Returns true if this character was part of one, and so is dealt with.
static bool skip_escape_sequence(int character)
{
    if (character == 0x1b)
    {
        escape = 1;
        return true;
    }

    if (escape == 1)
    {
        escape = character == '[' ? 2 : 0;
        return true;
    }

    if (escape == 2)
    {
        if (character >= 0x40 && character <= 0x7e)
        {
            escape = 0;
        }

        return true;
    }

    return false;
}

// Deal with one key typed at the prompt.
static void key(int character)
{
    if (character == '\r' || character == '\n')
    {
        enter();
        return;
    }

    if (skip_escape_sequence(character))
    {
        return;
    }

    if (character == '\b' || character == 0x7f) // backspace or delete
    {
        if (length && !line_too_long)
        {
            length--;
            console_write("\b \b"); // step back, blank the character, step back again
        }

        return;
    }

    bool printable = (character >= 0x20 && character <= 0x7e) || character == '\t';
    if (!printable || line_too_long)
    {
        return;
    }

    if (length == CONSOLE_LINE_SIZE)
    {
        line_too_long = true;
        return;
    }

    line[length++] = (char)character;
    char echo[] = {(char)character, '\0'};
    console_write(echo);
}

// Show the prompt, unless it is already showing or a process has the
// foreground. Calling this after anything that might have changed either
// is all it takes to bring the prompt back at the right moments: after a
// command has run, and after a foreground process has ended.
static void show_prompt(void)
{
    if (!prompt_shown && !process_foreground_running())
    {
        kernel_console_drain();
        console_write("> ");
        prompt_shown = true;
    }
}

// One turn of the console thread, made while holding the console lock.
// `character` is the key that was typed, or negative if there was none.
static void turn(int character)
{
    // A terminal sends Enter as CR, as LF, or as CR followed by LF. Either
    // character counts as Enter, so a LF straight after a CR is dropped: it
    // is the second half of an Enter that has already been dealt with.
    if (character >= 0)
    {
        bool second_half_of_enter = after_cr && character == '\n';
        after_cr = character == '\r';
        if (second_half_of_enter)
        {
            character = -1;
        }
    }

    // A foreground process takes the keys; otherwise they edit the command line
    if (character >= 0 && !process_input(character))
    {
        key(character);
    }

    process_poll();
    show_prompt();
}

void console_thread(void *arg)
{
    (void)arg;

    console_lock();
    startup_init();
    console_write("multi console (type help)\n");
    startup_run();
    show_prompt();
    console_unlock();
    kernel_console_drain();

    for (;;)
    {
        kernel_console_drain();
        int character = getchar_timeout_us(0); // negative if no key is waiting

        console_lock();
        turn(character);
        console_unlock();
        kernel_console_drain();

        if (character < 0)
        {
            thread_sleep(IDLE_SLEEP_MS);
        }
    }
}

bool parse_int(const char *text, uint32_t *id)
{
    uint32_t value = 0;
    if (!*text)
    {
        return false;
    }

    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        unsigned digit = (unsigned)(*text - '0');
        if (value > (UINT32_MAX - digit) / 10)
        {
            return false;
        }

        value = value * 10 + digit;
    }

    *id = value;
    return true;
}
