#include <assert.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// The console prints with printf(). Collect what it prints in `output`
// instead, so that the tests can check it.
static char output[4096];
static size_t output_length;

static int collect(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(output + output_length, sizeof output - output_length, format, args);
    va_end(args);
    assert(n >= 0 && (size_t)n < sizeof output - output_length);
    output_length += (size_t)n;
    return n;
}

#include "../src/process.h"
static uint8_t shared[KERNEL_SHARED_SIZE] __attribute__((aligned(8)));
#define printf collect
#include "../src/console.c"
#undef printf

static int calls;
static int arguments;
static char first_argument[CONSOLE_LINE_SIZE + 1];
static bool foreground;
static int foreground_keys;
static int last_foreground_key;
static const char *pending_output;
static unsigned lock_failures;
static unsigned startup_inits, startup_runs;
static bool stop_console, locked;
static jmp_buf console_stop;

void kernel_mutex_lock(struct kernel_mutex *m)
{
    assert(!m->owner);
    m->owner = (struct thread *)1;
    locked = true;
}

bool kernel_mutex_try_lock(struct kernel_mutex *m)
{
    if (lock_failures)
    {
        lock_failures--;
        return false;
    }

    kernel_mutex_lock(m);
    return true;
}

void kernel_mutex_unlock(struct kernel_mutex *m)
{
    assert(m->owner);
    m->owner = NULL;
    locked = false;
}

void thread_sleep(uint32_t ms)
{
    (void)ms;
}

void thread_yield(void)
{
}

int getchar_timeout_us(uint32_t timeout_us)
{
    (void)timeout_us;
    if (stop_console)
    {
        longjmp(console_stop, 1);
    }

    return -1;
}

void *kernel_shared_memory(size_t *size)
{
    if (size)
    {
        *size = KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE;
    }

    return shared + KERNEL_SHARED_RESERVED_SIZE;
}

void kernel_console_write(const char *text)
{
    collect("%s", text);
}

void kernel_console_drain(void)
{
    if (pending_output)
    {
        collect("%s", pending_output);
        pending_output = NULL;
    }
}

bool startup_init(void)
{
    assert(locked);
    startup_inits++;
    return true;
}

void startup_run(void)
{
    assert(locked && strstr(output, "rp2350_kernel console"));
    startup_runs++;
}

void startup_poll(void)
{
    assert(locked);
}

// Stand-ins for the apps: `echo` is a shell app, `fg` starts a foreground app
bool process_command(int argc, char **argv)
{
    if (strcmp(argv[0], "fg") == 0)
    {
        foreground = true;
        return true;
    }

    if (strcmp(argv[0], "echo") != 0)
    {
        return false;
    }

    calls++;
    arguments = argc;
    if (argc > 1)
    {
        snprintf(first_argument, sizeof first_argument, "%s", argv[1]);
    }

    console_write("ok\n");
    return true;
}

bool process_input(int character)
{
    if (foreground)
    {
        foreground_keys++;
        last_foreground_key = character;
    }

    return foreground;
}

void process_poll(void)
{
}

bool process_foreground_running(void)
{
    return foreground;
}

static void reset(void)
{
    output[0] = '\0';
    output_length = 0;
    calls = 0;
    arguments = 0;
    first_argument[0] = '\0';
}

static void type(const char *text)
{
    for (; *text; text++)
    {
        turn(*text);
    }
}

static void clear_editor(void)
{
    line[0] = '\0';
    length = cursor = 0;
    line_too_long = false;
    escape = escape_parameter = escape_modifier = 0;
    escape_modified = false;
    history_count = history_next = history_position = 0;
    memset(history, 0, sizeof history);
    draft[0] = '\0';
    draft_cursor = 0;
}

int main(void)
{
    // The prompt appears once, before anything is typed
    turn(-1);
    turn(-1);
    assert(strcmp(output, "> ") == 0);

    reset();
    type(" echo\tone  two\r\n");
    assert(calls == 1 && arguments == 3 && strcmp(first_argument, "one") == 0);
    assert(strstr(output, "ok\n> ") && !strstr(output, "unknown"));

    reset();
    type("echo\b\b\b\bhelp\n");
    assert(calls == 0 && strstr(output, "unknown command: help (try help)\n> "));

    reset();
    type("echo\x1b[D\n");
    assert(calls == 1 && arguments == 1);

    reset();
    type("echo\n\n");
    assert(calls == 1);

    reset();
    for (int i = 0; i < CONSOLE_LINE_SIZE + 1; i++)
    {
        turn('a');
    }

    type("ignored\r\n");
    assert(calls == 0 && strstr(output, "line too long\n> "));
    type("echo\n");
    assert(calls == 1);

    reset();
    type("echo");
    for (unsigned i = 0; i < CONSOLE_MAX_ARGS; i++)
    {
        type(" 1");
    }

    type("\n");
    assert(calls == 0 && strstr(output, "too many arguments"));
    type("echo");
    for (unsigned i = 1; i < CONSOLE_MAX_ARGS; i++)
    {
        type(" 1");
    }

    type("\n");
    assert(calls == 1 && arguments == CONSOLE_MAX_ARGS);

    reset();
    type("echo ");
    for (unsigned i = 5; i < CONSOLE_LINE_SIZE; i++)
    {
        type("x");
    }

    type("\n");
    assert(calls == 1 && arguments == 2 && strlen(first_argument) == CONSOLE_LINE_SIZE - 5);

    reset();
    type("echo\r\n");
    assert(calls == 1 && arguments == 1);
    turn(-1);
    assert(calls == 1);

    // While an app has the foreground it gets the keys, and there is no
    // prompt. The prompt comes back, once, when the app has ended.
    reset();
    type("fg\n");
    assert(foreground && !strstr(output, "> "));
    type("echo\n");
    turn(-1);
    assert(foreground_keys == 5 && calls == 0 && strcmp(output, "fg\n") == 0);
    foreground = false;
    turn(-1);
    turn(-1);
    assert(strcmp(output, "fg\n> ") == 0);
    type("echo\n");
    assert(calls == 1);

    reset();
    foreground = false;
    prompt_shown = false;
    pending_output = "dmesg output\n";
    turn(-1);
    assert(strcmp(output, "dmesg output\n> ") == 0);
    reset();
    lock_failures = 1;
    pending_output = "queued while locked\n";
    console_lock();
    assert(strcmp(output, "queued while locked\n") == 0);
    console_unlock();

    // The Enter that starts a foreground app is CR LF on some terminals. The
    // LF is not passed on to the app; a later Enter is, as one character.
    reset();
    foreground_keys = 0;
    type("fg\r\n");
    assert(foreground && foreground_keys == 0);
    type("\r\n");
    assert(foreground_keys == 1 && last_foreground_key == '\r');
    foreground = false;

    reset();
    prompt_shown = false;
    stop_console = true;
    if (setjmp(console_stop) == 0)
    {
        console_thread(NULL);
    }

    assert(startup_inits == 1 && startup_runs == 1 && !locked);
    assert(strstr(output, "rp2350_kernel console (type help)\n> "));

    stop_console = false;
    clear_editor();
    reset();
    type("echo ac");
    type("\x1b[D");
    type("b");
    assert(strcmp(line, "echo abc") == 0 && cursor == 7);
    assert(strstr(output, "\b") && strstr(output, "\x1b[K"));
    type("\n");
    assert(calls == 1 && strcmp(first_argument, "abc") == 0);

    clear_editor();
    reset();
    type("echo abcd");
    type("\x1b[H");
    assert(cursor == 0);
    type("\x1b[6C");
    assert(cursor == 6);
    type("\x1b[3~");
    assert(strcmp(line, "echo acd") == 0 && cursor == 6);
    type("\b");
    assert(strcmp(line, "echo cd") == 0 && cursor == 5);
    type("\x1b[F");
    assert(cursor == length);
    type("\n");
    assert(calls == 1 && strcmp(first_argument, "cd") == 0);

    clear_editor();
    reset();
    type("echo one two");
    type("\x17");
    assert(strcmp(line, "echo one ") == 0);
    type("three\n");
    assert(calls == 1 && arguments == 3 && strcmp(first_argument, "one") == 0);

    clear_editor();
    reset();
    type("echo abc def");
    type("\x1b[1~");
    type("\x1b[5C");
    type("\x0b");
    assert(strcmp(line, "echo ") == 0 && cursor == 5);
    type("new");
    type("\x1b[4~");
    type("\n");
    assert(calls == 1 && strcmp(first_argument, "new") == 0);

    clear_editor();
    reset();
    type("echo old");
    type("\x01");
    type("\x15");
    assert(strcmp(line, "echo old") == 0 && cursor == 0);
    type("\x1b[4~");
    type("\x15");
    assert(length == 0 && cursor == 0);
    type("echo clear");
    type("\x03");
    assert(length == 0 && cursor == 0 && strstr(output, "^C\n"));

    clear_editor();
    reset();
    type("  \n");
    assert(history_count == 0);
    type("echo one\n");
    type("echo two\n");
    type("echo two\n");
    assert(history_count == 2);
    type("echo draft");
    type("\x1b[A");
    assert(strcmp(line, "echo two") == 0 && cursor == length);
    type("\x1b[A");
    assert(strcmp(line, "echo one") == 0);
    type("\x1b[A");
    assert(strcmp(line, "echo one") == 0);
    type("\x1b[B");
    assert(strcmp(line, "echo two") == 0);
    type("\x1b[B");
    assert(strcmp(line, "echo draft") == 0);
    type("\n");
    assert(history_count == 3 && strcmp(first_argument, "draft") == 0);

    clear_editor();
    reset();
    for (unsigned i = 0; i < 30; i++)
    {
        char command[32];
        snprintf(command, sizeof command, "echo h%u\n", i);
        type(command);
    }

    assert(history_count == CONSOLE_HISTORY_SIZE);
    for (unsigned i = 0; i < CONSOLE_HISTORY_SIZE; i++)
    {
        type("\x1b[A");
    }

    assert(strcmp(line, "echo h5") == 0);
    type("\x1b[A");
    assert(strcmp(line, "echo h5") == 0);
    type("\x1b[B");
    assert(strcmp(line, "echo h6") == 0);

    clear_editor();
    reset();
    type("echo one two");
    type("\x1b[1;5D");
    assert(cursor == 9);
    type("\x1b[1;5C");
    assert(cursor == length);
    type("\x1bOD");
    assert(cursor == length - 1);
    type("\x1bOF");
    assert(cursor == length);
    type("\x0c");
    assert(strstr(output, "\x1b[2J\x1b[H> "));

    clear_editor();
    reset();
    for (unsigned i = 0; i < CONSOLE_LINE_SIZE + 1; i++)
    {
        type("a");
    }

    assert(length == CONSOLE_LINE_SIZE && line_too_long);
    type("\b");
    assert(!line_too_long && length == CONSOLE_LINE_SIZE - 1);
    type("b");
    assert(length == CONSOLE_LINE_SIZE && !line_too_long);

    puts("console tests passed");
    return 0;
}
