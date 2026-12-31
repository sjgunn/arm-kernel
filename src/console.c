// The console thread and the console lock: see console.h.

#include "console.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "process.h"
#include "kernel.h"
#include "startup.h"
#include "pico/stdlib.h"

#define IDLE_SLEEP_MS 10 // how long the thread sleeps when no key is waiting
#define USB_EVENT_CAPACITY 8

static char line[CONSOLE_LINE_SIZE + 1];                          // the command line typed so far
static size_t length;                                             // how many characters are in it
static size_t cursor;                                             // Cursor offset in the editable command line.
static bool line_too_long;                                        // more was typed than fits, so Enter will throw the line away
static bool after_cr;                                             // the last character received was CR
static unsigned escape;                                           // Current ANSI escape parser state.
static unsigned escape_parameter;                                 // Numeric parameter in the current escape sequence.
static unsigned escape_modifier;                                  // Modifier parameter in the current escape sequence.
static bool escape_modified;                                      // Whether the escape sequence supplied a modifier.
static bool prompt_shown;                                         // the prompt is on screen, waiting for a command
static char history[CONSOLE_HISTORY_SIZE][CONSOLE_LINE_SIZE + 1]; // Ring of recent command lines.
static unsigned history_count;                                    // Number of valid history entries.
static unsigned history_next;                                     // Next history ring slot to overwrite.
static unsigned history_position;                                 // Distance from draft to the selected history entry.
static char draft[CONSOLE_LINE_SIZE + 1];                         // Unsaved command retained while browsing history.
static size_t draft_cursor;                                       // Cursor position retained while browsing history.
static void (*usb_callback)(bool connected);
static uint8_t usb_mounted;
static uint8_t usb_events[USB_EVENT_CAPACITY];
static uint32_t usb_read, usb_write;

void console_set_usb_callback(void (*callback)(bool connected))
{
    usb_callback = callback;
}

void console_usb_event(bool connected)
{
    if (__atomic_exchange_n(&usb_mounted, connected, __ATOMIC_RELAXED) == connected)
    {
        return;
    }

    uint32_t write = __atomic_load_n(&usb_write, __ATOMIC_RELAXED);
    uint32_t read = __atomic_load_n(&usb_read, __ATOMIC_ACQUIRE);
    if (write - read == USB_EVENT_CAPACITY)
    {
        __atomic_store_n(&usb_events[(write - 1) % USB_EVENT_CAPACITY], connected, __ATOMIC_RELAXED);
        return;
    }

    __atomic_store_n(&usb_events[write % USB_EVENT_CAPACITY], connected, __ATOMIC_RELAXED);
    __atomic_store_n(&usb_write, write + 1, __ATOMIC_RELEASE);
}

static void console_poll_usb(void)
{
    while (usb_read != __atomic_load_n(&usb_write, __ATOMIC_ACQUIRE))
    {
        bool connected = __atomic_load_n(&usb_events[usb_read % USB_EVENT_CAPACITY], __ATOMIC_RELAXED);
        __atomic_store_n(&usb_read, usb_read + 1, __ATOMIC_RELEASE);
        if (usb_callback)
        {
            usb_callback(connected);
        }
    }
}

/**
 * @brief Return the console mutex stored in reserved shared RAM.
 * @returns Result of the operation.
 */
static struct kernel_mutex *output_mutex(void)
{
    return (struct kernel_mutex *)((uint8_t *)kernel_shared_memory(NULL) - KERNEL_SHARED_RESERVED_SIZE);
}

/**
 * @brief Move left.
 * @param count Number of items or columns.
 * @returns None.
 */
static void move_left(size_t count)
{
    if (count == 1)
    {
        console_write("\b");
    }

    else if (count)
    {
        console_printf("\x1b[%uD", (unsigned)count);
    }
}

/**
 * @brief Move right.
 * @param count Number of items or columns.
 * @returns None.
 */
static void move_right(size_t count)
{
    if (count)
    {
        console_printf("\x1b[%uC", (unsigned)count);
    }
}

/**
 * @brief Set cursor.
 * @param position Cursor, byte, or message position.
 * @returns None.
 */
static void set_cursor(size_t position)
{
    if (position < cursor)
    {
        move_left(cursor - position);
    }

    else if (position > cursor)
    {
        move_right(position - cursor);
    }

    cursor = position;
}

/**
 * @brief Redraw from.
 * @param position Cursor, byte, or message position.
 * @returns None.
 */
static void redraw_from(size_t position)
{
    console_write("\x1b[K");
    console_write(line + position);
    move_left(length - cursor);
}

/**
 * @brief Replace line.
 * @param text NUL-terminated text.
 * @param position Cursor, byte, or message position.
 * @returns None.
 */
static void replace_line(const char *text, size_t position)
{
    set_cursor(0);
    size_t size = strlen(text);
    if (size > CONSOLE_LINE_SIZE)
    {
        size = CONSOLE_LINE_SIZE;
    }

    memcpy(line, text, size);
    line[size] = '\0';
    length = size;
    cursor = position < size ? position : size;
    line_too_long = false;
    redraw_from(0);
}

/**
 * @brief Word character.
 * @param character Input character or key code.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool word_character(char character)
{
    return character != ' ' && character != '\t';
}

/**
 * @brief Previous word.
 * @returns Offset of the previous word boundary.
 */
static size_t previous_word(void)
{
    size_t position = cursor;
    while (position && !word_character(line[position - 1]))
    {
        position--;
    }

    while (position && word_character(line[position - 1]))
    {
        position--;
    }

    return position;
}

/**
 * @brief Next word.
 * @returns Offset of the next word boundary.
 */
static size_t next_word(void)
{
    size_t position = cursor;
    while (position < length && word_character(line[position]))
    {
        position++;
    }

    while (position < length && !word_character(line[position]))
    {
        position++;
    }

    return position;
}

/**
 * @brief Delete range.
 * @param start Start supplied by the caller.
 * @param end End supplied by the caller.
 * @returns None.
 */
static void delete_range(size_t start, size_t end)
{
    if (start >= end)
    {
        return;
    }

    size_t old_cursor = cursor;
    set_cursor(start);
    memmove(line + start, line + end, length - end + 1);
    length -= end - start;
    cursor = old_cursor > end ? old_cursor - (end - start) : old_cursor > start ? start
                                                                                : old_cursor;
    line_too_long = false;
    redraw_from(start);
}

/**
 * @brief Insert character.
 * @param character Input character or key code.
 * @returns None.
 */
static void insert_character(char character)
{
    if (line_too_long)
    {
        return;
    }

    if (length == CONSOLE_LINE_SIZE)
    {
        line_too_long = true;
        return;
    }

    if (character == '\t')
    {
        character = ' ';
    }

    size_t position = cursor;
    memmove(line + position + 1, line + position, length - position + 1);
    line[position] = character;
    length++;
    line[length] = '\0';
    cursor++;
    if (position + 1 == length)
    {
        char echo[] = {character, '\0'};
        console_write(echo);
    }

    else
    {
        redraw_from(position);
    }
}

/**
 * @brief History index.
 * @param position Cursor, byte, or message position.
 * @returns Result of the operation.
 */
static unsigned history_index(unsigned position)
{
    return (history_next + CONSOLE_HISTORY_SIZE - position) % CONSOLE_HISTORY_SIZE;
}

/**
 * @brief History add.
 * @returns None.
 */
static void history_add(void)
{
    size_t position = 0;
    while (position < length && !word_character(line[position]))
    {
        position++;
    }

    if (position == length || (history_count && strcmp(history[history_index(1)], line) == 0))
    {
        return;
    }

    memcpy(history[history_next], line, length + 1);
    history_next = (history_next + 1) % CONSOLE_HISTORY_SIZE;
    if (history_count < CONSOLE_HISTORY_SIZE)
    {
        history_count++;
    }
}

/**
 * @brief History move.
 * @param direction History direction: negative for older, positive for newer.
 * @returns None.
 */
static void history_move(int direction)
{
    if (direction < 0 && history_position < history_count)
    {
        if (!history_position)
        {
            memcpy(draft, line, length + 1);
            draft_cursor = cursor;
        }

        history_position++;
        replace_line(history[history_index(history_position)], CONSOLE_LINE_SIZE);
    }

    else if (direction > 0 && history_position)
    {
        if (--history_position)
        {
            replace_line(history[history_index(history_position)], CONSOLE_LINE_SIZE);
        }

        else
        {
            replace_line(draft, draft_cursor);
        }
    }
}

/**
 * @brief Split line.
 * @param argv Argument vector.
 * @returns Argument count, or -1 when too many arguments exist.
 */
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

/**
 * @brief Run line.
 * @returns None.
 */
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

/**
 * @brief Enter.
 * @returns None.
 */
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
        history_add();
        run_line();
    }

    length = 0;
    cursor = 0;
    line[0] = '\0';
    history_position = 0;
    draft[0] = '\0';
    draft_cursor = 0;
    line_too_long = false;
    escape = 0;
    prompt_shown = false;
}

/**
 * @brief Escape key.
 * @param character Input character or key code.
 * @returns None.
 */
static void escape_key(int character)
{
    switch (character)
    {
    case 'A':
        history_move(-1);
        break;

    case 'B':
        history_move(1);
        break;

    case 'C':
        if (escape_modified && escape_modifier == 5)
        {
            set_cursor(next_word());
        }

        else
        {
            size_t count = escape_parameter ? escape_parameter : 1;
            set_cursor(cursor + (count < length - cursor ? count : length - cursor));
        }

        break;

    case 'D':
        if (escape_modified && escape_modifier == 5)
        {
            set_cursor(previous_word());
        }

        else
        {
            size_t count = escape_parameter ? escape_parameter : 1;
            set_cursor(cursor - (count < cursor ? count : cursor));
        }

        break;

    case 'H':
        set_cursor(0);
        break;

    case 'F':
        set_cursor(length);
        break;

    case '~':
        if (escape_parameter == 1 || escape_parameter == 7)
        {
            set_cursor(0);
        }

        else if (escape_parameter == 4 || escape_parameter == 8)
        {
            set_cursor(length);
        }

        else if (escape_parameter == 3 && cursor < length)
        {
            delete_range(cursor, cursor + 1);
        }

        break;

    default:
        break;
    }
}

/**
 * @brief Escape sequence.
 * @param character Input character or key code.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool escape_sequence(int character)
{
    if (character == 0x1b)
    {
        escape = 1;
        escape_parameter = escape_modifier = 0;
        escape_modified = false;
        return true;
    }

    if (escape == 1)
    {
        if (character == '[' || character == 'O')
        {
            escape = character == '[' ? 2 : 3;
        }

        else
        {
            if (character == 'b')
            {
                set_cursor(previous_word());
            }

            else if (character == 'f')
            {
                set_cursor(next_word());
            }

            escape = 0;
        }

        return true;
    }

    if (escape == 2 || escape == 3)
    {
        if (escape == 2 && character >= '0' && character <= '9')
        {
            unsigned *value = escape_modified ? &escape_modifier : &escape_parameter;
            if (*value < 100)
            {
                *value = *value * 10 + (unsigned)(character - '0');
            }

            return true;
        }

        if (escape == 2 && character == ';')
        {
            escape_modified = true;
            return true;
        }

        if (character >= 0x40 && character <= 0x7e)
        {
            escape_key(character);
            escape = 0;
        }

        else
        {
            escape = 0;
        }

        return true;
    }

    return false;
}

/**
 * @brief Control key.
 * @param character Input character or key code.
 * @returns None.
 */
static void control_key(int character)
{
    switch (character)
    {
    case 0x01:
        set_cursor(0);
        break;
    case 0x02:
        if (cursor)
        {
            set_cursor(cursor - 1);
        }

        break;
    case 0x03:
        set_cursor(length);
        console_write("^C\n");
        line[0] = '\0';
        length = cursor = 0;
        line_too_long = false;
        history_position = 0;
        draft[0] = '\0';
        draft_cursor = 0;
        prompt_shown = false;
        break;
    case 0x04:
        if (cursor < length)
        {
            delete_range(cursor, cursor + 1);
        }

        break;
    case 0x05:
        set_cursor(length);
        break;
    case 0x06:
        if (cursor < length)
        {
            set_cursor(cursor + 1);
        }

        break;
    case 0x0b:
        delete_range(cursor, length);
        line_too_long = false;
        break;
    case 0x0c:
        console_write("\x1b[2J\x1b[H> ");
        console_write(line);
        move_left(length - cursor);
        prompt_shown = true;
        break;
    case 0x0e:
        history_move(1);
        break;
    case 0x10:
        history_move(-1);
        break;
    case 0x15:
        delete_range(0, cursor);
        line_too_long = false;
        break;
    case 0x17:
        delete_range(previous_word(), cursor);
        break;
    default:
        break;
    }
}

/**
 * @brief Key.
 * @param character Input character or key code.
 * @returns None.
 */
static void key(int character)
{
    if (character == '\r' || character == '\n')
    {
        enter();
        return;
    }

    if (escape_sequence(character))
    {
        return;
    }

    if (character == '\b' || character == 0x7f)
    {
        if (line_too_long)
        {
            line_too_long = false;
        }

        if (cursor)
        {
            delete_range(cursor - 1, cursor);
        }

        return;
    }

    if (character < 0x20 && character != '\t')
    {
        control_key(character);
        return;
    }

    bool printable = (character >= 0x20 && character <= 0x7e) || character == '\t';
    if (!printable)
    {
        return;
    }

    insert_character((char)character);
}

/**
 * @brief Show prompt.
 * @returns None.
 */
static void show_prompt(void)
{
    if (!prompt_shown && !process_foreground_running())
    {
        kernel_console_drain();
        console_write("> ");
        prompt_shown = true;
    }
}

/**
 * @brief Turn.
 * @param character Input character or key code.
 * @returns None.
 */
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

/**
 * @brief Acquire the console output lock, draining queued output while waiting.
 * @returns None.
 */
void console_lock(void)
{
    while (!kernel_mutex_try_lock(output_mutex()))
    {
        kernel_console_drain();
        thread_yield();
    }
}

/**
 * @brief Release the console output lock.
 * @returns None.
 */
void console_unlock(void)
{
    kernel_mutex_unlock(output_mutex());
}

/**
 * @brief Queue console output without acquiring the output lock.
 * @param text NUL-terminated text.
 * @returns None.
 */
void console_write(const char *text)
{
    kernel_console_write(text);
}

/**
 * @brief Format and queue console output; oversized output is reported explicitly.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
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

size_t console_read(char *out, size_t capacity, uint32_t timeout_ms)
{
    if (!out || !capacity)
    {
        return 0;
    }

    size_t read = 0;
    uint32_t start = kernel_ticks();
    uint32_t limit = timeout_ms / KERNEL_TICK_MS + (timeout_ms % KERNEL_TICK_MS != 0);
    for (;;)
    {
        int character = getchar_timeout_us(0);
        if (character >= 0)
        {
            out[read++] = (char)character;
            if (read == capacity)
            {
                break;
            }
        }

        if ((!limit && character < 0) || (limit && (uint32_t)(kernel_ticks() - start) >= limit))
        {
            break;
        }

        if (character < 0)
        {
            thread_sleep(KERNEL_TICK_MS);
        }
    }

    return read;
}

static bool console_cursor_position(const char *response, size_t length, uint16_t *rows, uint16_t *columns)
{
    for (size_t i = 0; i + 1 < length; i++)
    {
        if ((unsigned char)response[i] != 0x1b || response[i + 1] != '[')
        {
            continue;
        }

        unsigned row = 0, column = 0;
        bool separator = false;
        for (size_t index = i + 2; index < length; index++)
        {
            unsigned char c = (unsigned char)response[index];
            if (c >= '0' && c <= '9')
            {
                unsigned *value = separator ? &column : &row;
                unsigned digit = c - '0';
                if (*value > (65535u - digit) / 10)
                {
                    break;
                }

                *value = *value * 10 + digit;
            }

            else if (c == ';' && !separator)
            {
                separator = true;
            }

            else
            {
                if (c == 'R' && separator && row && column)
                {
                    *rows = (uint16_t)row;
                    *columns = (uint16_t)column;
                    return true;
                }

                break;
            }
        }
    }

    return false;
}

bool console_terminal_size(uint32_t timeout_ms, uint16_t *rows, uint16_t *columns)
{
    if (!rows || !columns)
    {
        return false;
    }

    console_lock();
    console_write("\x1b"
                  "7\x1b[999;999H\x1b[6n\x1b"
                  "8");
    kernel_console_drain();
    console_unlock();

    char response[32];
    size_t length = console_read(response, sizeof response, timeout_ms);
    return console_cursor_position(response, length, rows, columns);
}

/**
 * @brief Run the trusted console service and dispatch input to the current foreground process.
 * @param arg Opaque entry argument.
 * @returns None.
 */
void console_thread(void *arg)
{
    (void)arg;

    console_lock();
    startup_init();
    console_write("rp2350_kernel console (type help)\n");
    startup_run();
    show_prompt();
    console_unlock();
    kernel_console_drain();

    for (;;)
    {
        kernel_console_drain();
        console_poll_usb();
        int character = getchar_timeout_us(0); // negative if no key is waiting

        console_lock();
        turn(character);
        startup_poll();
        console_unlock();
        kernel_console_drain();

        if (character < 0)
        {
            thread_sleep(IDLE_SLEEP_MS);
        }
    }
}
