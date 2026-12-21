// Which app is shown and given the keys: foreground, background, and attach.

#include <assert.h>
#include <stdarg.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/apps/apps.c"

// Stand-ins for the console. They check that the lock is taken once, and
// held whenever something is printed.
static char output[1024];
static bool locked;
static char logged_category[32], logged_text[100];
static enum severity logged_severity;

void kernel_messagev(const char *category, enum severity severity, const char *format, va_list args)
{
    snprintf(logged_category, sizeof logged_category, "%s", category);
    vsnprintf(logged_text, sizeof logged_text, format, args);
    logged_severity = severity;
}

void console_lock(void) { assert(!locked); locked = true; }
void console_unlock(void) { assert(locked); locked = false; }
void console_write(const char *text)
{
    assert(locked && strlen(output) + strlen(text) < sizeof output);
    strcat(output, text);
}
void console_printf(const char *format, ...)
{
    char text[160];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    console_write(text);
}

// Stand-ins for the kernel. There is one app thread at a time, and it runs
// only when the test calls run_app().
static struct thread the_thread;
static thread_entry_t app_thread_entry;
static void *app_thread_arg;
static bool alive;
static bool cancel_requested;

struct thread *thread_create_sized(const char *name, thread_entry_t entry, void *arg, size_t stack_size)
{
    (void)name;
    (void)stack_size;
    assert(!alive);
    the_thread.id++;
    app_thread_entry = entry;
    app_thread_arg = arg;
    alive = true;
    cancel_requested = false;
    return &the_thread;
}
bool thread_exists(uint32_t id) { return alive && id == the_thread.id; }
bool thread_cancel(uint32_t id) { cancel_requested = thread_exists(id); return cancel_requested; }
bool thread_cancel_requested(uint32_t id) { return thread_exists(id) && cancel_requested; }
bool thread_is_idle(uint32_t id) { return id == 2 || id == 3; }
bool thread_cancelled(void) { return cancel_requested; }
bool thread_kill(uint32_t id) { bool existed = thread_exists(id); alive = false; return existed; }
void thread_sleep(uint32_t ms) { (void)ms; }
void kernel_mutex_lock(struct kernel_mutex *m) { assert(!m->owner); m->owner = &the_thread; }
void kernel_mutex_unlock(struct kernel_mutex *m) { assert(m->owner); m->owner = NULL; }

// Two apps to test with. `counter` prints a line and reads a key each time
// it runs; `top` prints two lines as one block.
static int key_read;

static void talk(struct app_context *context)
{
    app_printf(context, "hello\n");
    key_read = app_getchar(context);
}

static void two_lines(struct app_context *context)
{
    app_print_begin(context);
    app_printf(context, "one\n");
    app_printf(context, "two\n");
    app_print_end(context);
}

const struct app app_counter = {.name = "counter", .entry = talk};
const struct app app_top = {.name = "top", .entry = two_lines};
const struct app app_help = {.name = "help"};
const struct app app_run = {.name = "run"};
const struct app app_attach = {.name = "attach"};
const struct app app_kill_command = {.name = "kill"};
const struct app app_blink = {.name = "blink"};
const struct app app_reboot = {.name = "reboot"};
const struct app app_usbboot = {.name = "usbboot"};
const struct app app_thread = {.name = "thread"};
const struct app app_heap = {.name = "heap"};
const struct app app_dmesg = {.name = "dmesg"};

// Start an app as the console thread would, ending the one before it.
static uint32_t start(char *name, bool in_foreground)
{
    char *argv[] = {name};
    alive = false;
    console_lock();
    apps_poll();
    uint32_t id = apps_launch(name, 1, argv, in_foreground, true);
    console_unlock();
    assert(id);
    return id;
}

// Give the app's thread a turn, and return what it printed.
static const char *run_app(void)
{
    output[0] = '\0';
    key_read = -1;
    app_thread_entry(app_thread_arg);
    assert(!locked);
    return output;
}

// Type a key, as the console thread would. Returns whether an app took it.
static bool type(int character)
{
    console_lock();
    bool taken = apps_input(character);
    console_unlock();
    return taken;
}

static bool attach(uint32_t id)
{
    console_lock();
    bool attached_to_it = apps_attach(id);
    console_unlock();
    return attached_to_it;
}

int main(void)
{
    // A foreground app is shown and gets the keys. Ctrl-C asks it to stop.
    start("counter", true);
    uint32_t generation;
    assert(app_visible(&sessions[0].context, &generation));
    uint32_t previous = generation;
    assert(type('x'));
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'x');
    assert(type(0x03) && cancel_requested && apps_foreground_running());

    // A background app is not shown and gets no keys
    uint32_t id = start("counter", false);
    assert(!app_visible(&sessions[0].context, &generation) && generation > previous);
    previous = generation;
    assert(!type('x'));
    assert(strcmp(run_app(), "") == 0 && key_read == -1);

    // Attached, it is shown and gets the keys
    assert(!attach(id + 1) && !apps_foreground_running());
    assert(attach(id) && apps_foreground_running());
    assert(app_visible(&sessions[0].context, &generation) && generation > previous);
    previous = generation;
    assert(type('y'));
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'y');

    // Ctrl-C detaches it, and does not ask it to stop
    assert(type(0x03) && !apps_foreground_running());
    assert(!app_visible(&sessions[0].context, &generation) && generation > previous);
    assert(alive && !cancel_requested);
    assert(!type('z'));
    assert(strcmp(run_app(), "") == 0 && key_read == -1);

    // Attached again. Only Ctrl-C is special: q is a key like any other.
    assert(attach(id));
    assert(type('q') && !cancel_requested);
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'q');

    // Ctrl-C stops an app started in the foreground after an attach
    start("counter", true);
    assert(type(0x03) && cancel_requested && apps_foreground_running());

    // A block is shown whole in the foreground, and not at all in the background
    id = start("top", false);
    assert(strcmp(run_app(), "") == 0);
    assert(attach(id));
    assert(strcmp(run_app(), "one\ntwo\n") == 0);

    // App names are used even when shell apps run on the console thread
    char *argv[] = {"kill"};
    struct app_context shell = {.argc = 1, .argv = argv};
    app_message(&shell, SEVERITY_WARNING, "tid %u is %s", 42, "gone");
    assert(strcmp(logged_category, "kill") == 0 && strcmp(logged_text, "tid 42 is gone") == 0);
    assert(logged_severity == SEVERITY_WARNING);
    struct app_context empty = {0};
    app_message(&empty, SEVERITY_NORMAL, "plain");
    assert(strcmp(logged_category, "console") == 0 && strcmp(logged_text, "plain") == 0);
    struct app_context *running = &sessions[0].context;
    app_message(running, SEVERITY_ERROR, "value %d", 17);
    assert(strcmp(logged_category, "top") == 0 && strcmp(logged_text, "value 17") == 0);
    assert(logged_severity == SEVERITY_ERROR);

    puts("foreground tests passed");
    return 0;
}
