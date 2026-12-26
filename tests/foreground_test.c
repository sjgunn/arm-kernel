// Which app is shown and given the keys: foreground, background, and attach.

#include <assert.h>
#include <stdarg.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/kernel.h"
#if __SIZEOF_POINTER__ == 8
#undef KERNEL_SHARED_RESERVED_SIZE
#undef KERNEL_SHARED_SIZE
#define KERNEL_SHARED_RESERVED_SIZE 32768
#define KERNEL_SHARED_SIZE (KERNEL_SHARED_RESERVED_SIZE + 2048)
#endif

#define main processes_main
#include "../src/process.c"
#undef main

void kernel_process_exit_code(int code)
{
    (void)code;
}

static uint8_t shared[KERNEL_SHARED_SIZE] __attribute__((aligned(8)));

void *kernel_shared_memory(size_t *size)
{
    if (size)
    {
        *size = KERNEL_SHARED_SIZE - KERNEL_SHARED_RESERVED_SIZE;
    }

    return shared + KERNEL_SHARED_RESERVED_SIZE;
}

// Stand-ins for the console. They check that the lock is taken once, and
// held whenever something is printed.
static char output[1024];
static bool locked;
static unsigned console_locks;
static char logged_category[32], logged_text[100];
static enum severity logged_severity;
static uint32_t kernel_foreground;

void kernel_set_foreground_process(uint32_t id)
{
    kernel_foreground = id;
}

void kernel_messagev(const char *category, enum severity severity, const char *format, va_list args)
{
    snprintf(logged_category, sizeof logged_category, "%s", category);
    vsnprintf(logged_text, sizeof logged_text, format, args);
    logged_severity = severity;
}

void kernel_message(const char *category, enum severity severity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    kernel_messagev(category, severity, format, args);
    va_end(args);
}

void console_lock(void)
{
    assert(!locked);
    locked = true;
    console_locks++;
}

void console_unlock(void)
{
    assert(locked);
    locked = false;
}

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
static process_entry_t process_thread_entry;
static void *process_thread_arg;
static bool alive;
static bool cancel_requested;
static bool scheduler_started;

bool kernel_started(void)
{
    return scheduler_started;
}

uint32_t process_current_id(void)
{
    return alive ? the_thread.id : 0;
}

uint32_t process_create_sized(const char *name, process_entry_t entry, void *arg, size_t stack_size)
{
    (void)name;
    (void)stack_size;
    assert(!alive);
    the_thread.id++;
    process_thread_entry = entry;
    process_thread_arg = arg;
    alive = true;
    cancel_requested = false;
    return the_thread.id;
}

bool process_exists(uint32_t id)
{
    return alive && id == the_thread.id;
}

bool process_cancel(uint32_t id)
{
    cancel_requested = process_exists(id);
    return cancel_requested;
}

bool process_cancel_requested(uint32_t id)
{
    return process_exists(id) && cancel_requested;
}

bool kernel_is_idle(uint32_t id)
{
    return id == 2 || id == 3;
}

bool process_cancelled(void)
{
    return cancel_requested;
}

bool process_kill(uint32_t id)
{
    bool existed = process_exists(id);
    alive = false;
    return existed;
}

void thread_sleep(uint32_t ms)
{
    (void)ms;
}

void thread_yield(void)
{
}

void kernel_mutex_lock(struct kernel_mutex *m)
{
    assert(!m->owner);
    m->owner = &the_thread;
}

void kernel_mutex_unlock(struct kernel_mutex *m)
{
    assert(m->owner);
    m->owner = NULL;
}

// Two apps to test with. `counter` prints a line and reads a key each time
// it runs; `top` prints two lines as one block.
static int key_read;
static bool two_line_mode;

static int talk(int argc, char **argv)
{
    if (argc > 1)
    {
        assert(argc == 3 && strcmp(argv[1], "alpha") == 0 && strcmp(argv[2], "beta") == 0);
    }

    process_printf("hello\n");
    key_read = process_getchar();
    return 0;
}

static int two_lines(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    process_print_begin();
    process_printf("one\n");
    process_printf("two\n");
    process_print_end();
    return 0;
}

static int top_entry(int argc, char **argv)
{
    if (two_line_mode)
    {
        return two_lines(argc, argv);
    }

    else
    {
        return talk(argc, argv);
    }
}

const struct process app_counter = {.name = "counter", .singleton = true, .entry = talk};
const struct process app_top = {.name = "top", .entry = top_entry};
static int shell_entry(int argc, char **argv)
{
    assert(argc == 1 && strcmp(argv[0], "help") == 0 && process_id() == 0);
    return 7;
}

const struct process app_help = {.name = "help", .shell = true, .entry = shell_entry};
static int unused_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

const struct process app_run = {.name = "run", .entry = unused_entry};
const struct process app_attach = {.name = "attach", .entry = unused_entry};
const struct process app_kill = {.name = "kill", .entry = unused_entry};
const struct process app_blink = {.name = "blink", .entry = unused_entry};
const struct process app_reboot = {.name = "reboot", .entry = unused_entry};
const struct process app_usbboot = {.name = "usbboot", .entry = unused_entry};
const struct process process_thread = {.name = "thread"};
const struct process process_heap = {.name = "heap"};
const struct process app_dmesg = {.name = "dmesg", .entry = unused_entry};
const struct process app_bench = {.name = "bench", .singleton = true};
const struct process app_test = {.name = "test", .entry = unused_entry};
const struct process app_shared = {.name = "shared", .entry = unused_entry};
static int startup_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return 0;
}

const struct process app_startup = {.name = "startup", .shell = true, .entry = startup_entry};
const struct process app_thread = {.name = "thread", .entry = unused_entry};
static int invoked;

static int invoke_entry(int argc, char **argv)
{
    assert(argc == 1 && strcmp(argv[0], "watch") == 0);
    return ++invoked;
}

const struct process app_watch = {.name = "watch", .entry = invoke_entry};

static const struct process *const test_processes[] = {
    &app_attach, &app_counter, &app_dmesg, &app_help, &app_kill,
    &app_reboot, &app_run, &app_shared, &app_startup, &app_test,
    &app_thread, &app_top, &app_usbboot, &app_watch, &app_blink,
};

static bool register_processes(void)
{
    return process_register(test_processes, sizeof test_processes / sizeof test_processes[0]);
}

// Start an app as the console thread would, ending the one before it.
static uint32_t start(char *name, bool in_foreground)
{
    char *argv[] = {name};
    alive = false;
    console_lock();
    process_poll();
    uint32_t id = process_launch(name, 1, argv, in_foreground, true);
    console_unlock();
    assert(id);
    return id;
}

// Give the app's thread a turn, and return what it printed.
static const char *run_app(void)
{
    output[0] = '\0';
    key_read = -1;
    process_thread_entry(process_thread_arg);
    assert(!locked);
    return output;
}

// Type a key, as the console thread would. Returns whether an app took it.
static bool type(int character)
{
    console_lock();
    bool taken = process_input(character);
    console_unlock();
    return taken;
}

static bool attach(uint32_t id)
{
    console_lock();
    bool attached_to_it = process_attach(id);
    console_unlock();
    return attached_to_it;
}

int main(void)
{
    assert(!process_name_at(0) && !process_known("top"));
    assert(!process_register(NULL, 1));
    const struct process invalid = {.name = "invalid"};
    const struct process *invalid_list[] = {&invalid};
    assert(!process_register(invalid_list, 1));
    const struct process *duplicate[] = {&app_top, &app_top};
    assert(!process_register(duplicate, 2));
    scheduler_started = true;
    assert(!register_processes());
    scheduler_started = false;
    assert(register_processes());
    char formatted[8];
    process_format_args(1, NULL, formatted, sizeof formatted);
    assert(strcmp(formatted, "no args") == 0);
    char *arguments[] = {"top", "one", "two"};
    process_format_args(3, arguments, formatted, sizeof formatted);
    assert(strcmp(formatted, "args on") == 0);
    assert(find_process("help") && find_process("top") && find_process("usbboot") && find_process("reboot") && find_process("dmesg") &&
           find_process("run") && find_process("attach") && find_process("kill") && find_process("startup") && find_process("shared") && find_process("thread"));
    assert(find_process("blink") && !find_process("bench") && find_process("counter"));
    assert(process_known("watch") && !process_known("missing"));
    assert(process_shell("startup") && process_shell("help") && !process_shell("counter"));
    assert(strcmp(process_name_at(0), "attach") == 0);
    bool startup_listed = false;
    unsigned name_count = 0;
    while (process_name_at(name_count))
    {
        startup_listed |= strcmp(process_name_at(name_count), "startup") == 0;
        name_count++;
    }

    assert(startup_listed && !process_name_at(name_count));
    // A foreground app is shown and gets the keys. Ctrl-C asks it to stop.
    uint32_t id = start("top", true);
    assert(kernel_foreground == id);
    assert(strcmp(logged_category, "process") != 0);
    unsigned locks = console_locks;
    process_print_begin();
    process_print_begin();
    assert(console_locks == locks + 1 && locked);
    process_print_end();
    assert(locked);
    process_print_end();
    assert(!locked);
    uint32_t generation;
    assert(process_visible(&generation));
    assert(process_id() == the_thread.id);
    uint32_t previous = generation;
    assert(type('x'));
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'x');
    assert(find_session(id) && find_session(id)->finished);
    assert(type(0x03) && cancel_requested && process_foreground_running());
    console_lock();
    process_poll();
    console_unlock();
    assert(!process_foreground_running());
    assert(!kernel_foreground);

    // A background app is not shown and gets no keys
    id = start("top", false);
    assert(!kernel_foreground);
    assert(!process_visible(&generation) && generation > previous);
    previous = generation;
    assert(!type('x'));
    locks = console_locks;
    int written = 0;
    process_printf("ignored %n", &written);
    process_print("ignored\n");
    assert(written == 0 && console_locks == locks);
    assert(strcmp(run_app(), "") == 0 && key_read == -1);
    assert(console_locks == locks);

    // Attached, it is shown and gets the keys
    assert(!attach(id + 1) && !process_foreground_running());
    assert(attach(id) && process_foreground_running());
    assert(kernel_foreground == id);
    assert(process_visible(&generation) && generation > previous);
    previous = generation;
    assert(type('y'));
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'y');

    // Ctrl-C detaches it, and does not ask it to stop
    assert(type(0x03) && !process_foreground_running());
    assert(!kernel_foreground);
    assert(!process_visible(&generation) && generation > previous);
    assert(alive && !cancel_requested);
    assert(!type('z'));
    assert(strcmp(run_app(), "") == 0 && key_read == -1);

    // Attached again. Only Ctrl-C is special: q is a key like any other.
    assert(attach(id));
    assert(type('q') && !cancel_requested);
    assert(strcmp(run_app(), "hello\n") == 0 && key_read == 'q');

    // Ctrl-C stops an app started in the foreground after an attach
    start("top", true);
    assert(type(0x03) && cancel_requested && process_foreground_running());

    // A block is shown whole in the foreground, and not at all in the background
    two_line_mode = true;
    id = start("top", false);
    locks = console_locks;
    assert(strcmp(run_app(), "") == 0);
    assert(console_locks == locks);
    assert(attach(id));
    locks = console_locks;
    assert(strcmp(run_app(), "one\ntwo\n") == 0);
    assert(console_locks == locks + 1);

    id = start("top", false);
    locks = console_locks;
    process_print_begin();
    assert(console_locks == locks);
    assert(attach(id));
    locks = console_locks;
    output[0] = '\0';
    process_printf("late\n");
    process_print_end();
    assert(strcmp(output, "late\n") == 0 && console_locks == locks + 1);

    alive = false;
    console_lock();
    process_poll();
    char *with_args[] = {"top", "alpha", "beta"};
    id = process_launch("top", 3, with_args, true, true);
    console_unlock();
    assert(id);
    two_line_mode = false;
    assert(strcmp(run_app(), "hello\n") == 0);

    // App names are used even when shell apps run on the console thread
    char *argv[] = {"kill"};
    struct process_registry *state = process_state();
    alive = false;
    state->shell_context = (struct process_context){.argc = 1, .argv = argv};
    state->shell_owner = process_current_id();
    state->shell_active = true;
    assert(process_id() == 0);
    console_lock();
    process_message(SEVERITY_WARNING, "tid %u is %s", 42, "gone");
    console_unlock();
    assert(strcmp(logged_category, "kill") == 0 && strcmp(logged_text, "tid 42 is gone") == 0);
    assert(logged_severity == SEVERITY_WARNING);
    state->shell_active = false;
    alive = false;
    console_lock();
    process_message(SEVERITY_NORMAL, "plain");
    console_unlock();
    assert(strcmp(logged_category, "console") == 0 && strcmp(logged_text, "plain") == 0);
    alive = true;
    process_message(SEVERITY_ERROR, "value %d", 17);
    assert(strcmp(logged_category, "top") == 0 && strcmp(logged_text, "value 17") == 0);
    assert(logged_severity == SEVERITY_ERROR);

    alive = false;
    console_lock();
    process_poll();
    char *counter[] = {"counter"};
    uint32_t first = process_launch("counter", 1, counter, false, true);
    assert(first && !process_launch("counter", 1, counter, false, true));
    assert(strstr(output, "counter: already running"));
    alive = false;
    process_poll();
    assert(process_launch("counter", 1, counter, false, true) > first);
    console_unlock();

    memset(process_state(), 0, sizeof *process_state());
    assert(register_processes());
    uint32_t ids[KERNEL_MAX_PROCESSES];
    char *top_args[] = {"top"};
    console_lock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        alive = false;
        ids[i] = process_launch("top", 1, top_args, false, true);
        assert(ids[i] && find_session(ids[i]));
    }

    alive = false;
    assert(!process_launch("top", 1, top_args, false, true));
    assert(strstr(output, "no process session available"));
    console_unlock();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        assert(find_session(ids[i]));
    }

    alive = true;
    the_thread.id = 999;
    locks = console_locks;
    output[0] = '\0';
    process_printf("unknown\n");
    assert(output[0] == '\0' && console_locks == locks);
    alive = false;

    char *invoke_args[] = {"watch"};
    int result = 0;
    assert(process_invoke("watch", 1, invoke_args, &result) && result == 1);
    assert(!process_invoke("missing", 1, invoke_args, &result));
    char *help_args[] = {"help"};
    assert(process_invoke("help", 1, help_args, &result) && result == 7);

    puts("foreground tests passed");
    return 0;
}
