#include "apps.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../kernel.h"

#define APP_INPUT_SIZE 32

struct app_session
{
    bool active;
    bool in_block; // its thread is between app_print_begin() and app_print_end(), so holds the console lock
    uint32_t id;
    const struct app *app;
    struct app_context context;
    char arguments[CONSOLE_LINE_SIZE + 1];
    char *argv[CONSOLE_MAX_ARGS];
    struct kernel_mutex input_lock;
    unsigned char input[APP_INPUT_SIZE];
    unsigned input_head;
    unsigned input_tail;
    bool input_overflow;
};

// The running apps, the foreground one, and `attached` are guarded by the
// console lock.
static struct app_session sessions[KERNEL_MAX_THREADS];

// The app in the foreground, or NULL. It is the only app whose output is
// shown, and the only one that is given the keys that are typed.
static struct app_session *foreground;
static uint32_t foreground_generation;

// The foreground app was started with `run` and brought to the foreground
// with `attach`. Ctrl-C then puts it back in the background instead of
// stopping it.
static bool attached;

static unsigned help_match;

static const struct app *const apps[] = {&app_help, &app_run, &app_attach, &app_kill_command, &app_counter, &app_top, &app_blink, &app_reboot, &app_usbboot, &app_thread, &app_float, &app_bench, &app_heap, &app_dmesg};

static void set_foreground(struct app_session *session)
{
    if (foreground != session)
    {
        foreground = session;
        foreground_generation++;
    }
}

static const struct app *find_app(const char *name)
{
    for (size_t i = 0; i < sizeof apps / sizeof apps[0]; i++)
    {
        if (strcmp(apps[i]->name, name) == 0)
        {
            return apps[i];
        }
    }
    return NULL;
}

void apps_help(void)
{
    console_write("apps:\n");
    for (size_t i = 0; i < sizeof apps / sizeof apps[0]; i++)
    {
        size_t stack = apps[i]->stack_size ? apps[i]->stack_size : KERNEL_STACK_SIZE;
        console_printf("  %-8s %s (stack %lu)\n", apps[i]->name, apps[i]->help, (unsigned long)stack);
    }

    console_write("Use <app> [args] in the foreground; q or Ctrl-C stops it.\n");
    console_write("Use run <app> [args] in the background, where its output is not shown.\n");
    console_write("Use attach <tid> to bring it to the foreground; Ctrl-C puts it back.\n");
    console_write("Use kill <tid> to request a stop; -9 forces it.\n");
    console_write("Use help <app>, or ? / help while an app is foreground.\n");
}

bool apps_describe(const char *name)
{
    const struct app *app = find_app(name);
    if (!app)
    {
        return false;
    }
    size_t stack = app->stack_size ? app->stack_size : KERNEL_STACK_SIZE;
    console_printf("%s: %s (stack %lu)\n", app->name, app->help, (unsigned long)stack);
    if (app->usage)
        console_write(app->usage);
    if (app->shell)
        console_write("Runs directly in the console.\n");
    else
        console_write("Foreground: q or Ctrl-C stops it; ? or help shows help.\n");
    return true;
}

// The running app whose thread has this ID, or NULL.
static struct app_session *find_session(uint32_t id)
{
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        if (sessions[i].active && sessions[i].id == id)
        {
            return &sessions[i];
        }
    }
    return NULL;
}

bool apps_command_line(uint32_t id, char *text, size_t size)
{
    const struct app_session *session = find_session(id);
    if (!size || !session)
    {
        return false;
    }

    size_t used = 0;
    text[0] = '\0';

    for (int arg = 0; arg < session->context.argc; arg++)
    {
        int length = snprintf(text + used, size - used, arg ? " %s" : "%s", session->argv[arg]);
        if (length < 0 || (size_t)length >= size - used)
        {
            break; // no room for the rest; what fitted is terminated
        }

        used += (size_t)length;
    }

    return true;
}

bool app_parse_int(const char *text, uint32_t *id)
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
    if (!value)
    {
        return false;
    }
    *id = value;
    return true;
}

int apps_stack_args(int argc, char **argv, size_t *stack_size)
{
    if (!argc || strcmp(argv[0], "--stack") != 0)
    {
        return 0;
    }
    if (argc < 2)
    {
        return -1;
    }
    size_t n = 0;
    const char *p = argv[1];
    if (!*p)
        return -1;
    for (; *p; p++)
    {
        if (*p < '0' || *p > '9')
            return -1;
        unsigned digit = (unsigned)(*p - '0');
        if (n > (65536u - digit) / 10)
            return -1;
        n = n * 10 + digit;
    }
    if (n < 128 || n > 65536)
        return -1;
    *stack_size = n;
    return 2;
}

// Print for an app. What a background app prints is thrown away.
static void write_text(struct app_context *context, const char *text)
{
    struct app_session *session = context->session;
    if (!session)
    {
        // A shell app that the console thread is running directly. That
        // thread holds the console lock already.
        console_write(text);
    }
    else if (session->in_block)
    {
        if (session == foreground)
        {
            console_write(text);
        }
    }
    else
    {
        console_lock();
        if (session == foreground)
        {
            console_write(text);
        }
        console_unlock();
    }
}

void app_print_begin(struct app_context *context)
{
    if (context->session)
    {
        console_lock();
        context->session->in_block = true;
    }
}

void app_print_end(struct app_context *context)
{
    if (context->session)
    {
        context->session->in_block = false;
        console_unlock();
    }
}

void app_message(struct app_context *context, enum severity severity, const char *format, ...)
{
    const char *name = context->session ? context->session->app->name : context->argc > 0 ? context->argv[0]
                                                                                          : "console";
    va_list args;
    va_start(args, format);
    kernel_messagev(name, severity, format, args);
    va_end(args);
}

void app_print(struct app_context *context, const char *text)
{
    write_text(context, text);
}

bool app_visible(struct app_context *context, uint32_t *generation)
{
    if (!context->session)
    {
        if (generation) *generation = foreground_generation;
        return true;
    }
    console_lock();
    bool visible = foreground == context->session;
    if (generation) *generation = foreground_generation;
    console_unlock();
    return visible;
}

void app_printf(struct app_context *context, const char *format, ...)
{
    char text[384];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof text)
    {
        write_text(context, "app: output too long\n");
        return;
    }
    write_text(context, text);
}

int app_getchar(struct app_context *context)
{
    struct app_session *session = context->session;
    if (!session)
    {
        return -1;
    }
    kernel_mutex_lock(&session->input_lock);
    if (session->input_overflow)
    {
        session->input_overflow = false;
        kernel_mutex_unlock(&session->input_lock);
        return -2;
    }
    int character = -1;
    if (session->input_head != session->input_tail)
    {
        character = session->input[session->input_head];
        session->input_head = (session->input_head + 1) % APP_INPUT_SIZE;
    }
    kernel_mutex_unlock(&session->input_lock);
    return character;
}

void app_sleep(struct app_context *context, uint32_t milliseconds)
{
    (void)context;
    thread_sleep(milliseconds);
}

uint32_t app_id(struct app_context *context)
{
    return context->session ? context->session->id : 0;
}

bool app_kill(uint32_t id)
{
    return thread_kill(id);
}

bool app_cancel(uint32_t id)
{
    return thread_cancel(id);
}

bool app_thread_idle(uint32_t id)
{
    return thread_is_idle(id);
}

bool app_cancelled(struct app_context *context)
{
    (void)context;
    return thread_cancelled();
}

bool app_cancel_requested(uint32_t id)
{
    return thread_cancel_requested(id);
}

static bool copy_arguments(struct app_session *session, int argc, char **argv)
{
    size_t used = 0;
    for (int i = 0; i < argc; i++)
    {
        size_t length = strlen(argv[i]);
        if (used + length + 1 > sizeof session->arguments)
        {
            return false;
        }
        session->argv[i] = session->arguments + used;
        memcpy(session->arguments + used, argv[i], length + 1);
        used += length + 1;
    }
    return true;
}

static void app_entry(void *arg)
{
    struct app_session *session = arg;
    session->app->entry(&session->context);
    if (session->app->cleanup)
        session->app->cleanup(&session->context);
}

uint32_t apps_launch(const char *name, int argc, char **argv, bool is_foreground, bool from_console)
{
    return apps_launch_sized(name, argc, argv, is_foreground, from_console, 0);
}

uint32_t apps_launch_sized(const char *name, int argc, char **argv, bool is_foreground, bool from_console, size_t stack_size)
{
    if (argc < 1 || (is_foreground && !from_console))
    {
        return 0;
    }
    const struct app *app = find_app(name);
    if (!app)
    {
        if (from_console)
            console_printf("unknown app: %s (try help)\n", name);
        return 0;
    }
    if (!stack_size && argc > 1)
    {
        int consumed = apps_stack_args(argc - 1, argv + 1, &stack_size);
        if (consumed < 0)
        {
            if (from_console)
                console_write("usage: --stack <128-65536 bytes>\n");
            return 0;
        }
        if (consumed)
        {
            for (int i = 1; i < argc - consumed; i++)
                argv[i] = argv[i + consumed];
            argc -= consumed;
        }
    }
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        struct app_session *session = &sessions[i];
        if (session->active)
        {
            continue;
        }
        memset(session, 0, sizeof *session);
        if (!copy_arguments(session, argc, argv))
        {
            if (from_console)
                console_write("app arguments too long\n");
            return 0;
        }
        session->app = app;
        session->context.argc = argc;
        session->context.argv = session->argv;
        session->context.session = session;
        session->active = true;
        if (!stack_size)
        {
            stack_size = app->stack_size ? app->stack_size : KERNEL_STACK_SIZE;
        }

        struct thread *app_thread = thread_create_sized(app->name, app_entry, session, stack_size);
        if (!app_thread)
        {
            session->active = false;
            if (from_console)
            {
                console_write("could not start app (no thread slot or stack memory)\n");
            }

            return 0;
        }

        session->id = app_thread->id;

        if (is_foreground)
        {
            set_foreground(session);
            attached = false;
            help_match = 0;
        }

        return session->id;
    }

    if (from_console)
    {
        console_write("no app session available\n");
    }

    return 0;
}

bool apps_command(int argc, char **argv)
{
    const struct app *app = find_app(argv[0]);
    if (!app)
    {
        return false;
    }
    if (app->shell)
    {
        struct app_context context = {.argc = argc, .argv = argv};
        app->entry(&context);
        if (app->cleanup)
            app->cleanup(&context);
    }
    else
    {
        size_t stack = 0;
        int consumed = apps_stack_args(argc - 1, argv + 1, &stack);
        if (consumed < 0)
        {
            console_write("usage: --stack <128-65536 bytes>\n");
            return true;
        }
        if (consumed)
        {
            for (int i = 1; i < argc - consumed; i++)
                argv[i] = argv[i + consumed];
            argc -= consumed;
        }
        if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0))
        {
            apps_describe(app->name);
            return true;
        }
        apps_launch_sized(app->name, argc, argv, true, true, stack);
    }
    return true;
}

static void queue_character(struct app_session *session, int character)
{
    kernel_mutex_lock(&session->input_lock);
    unsigned next = (session->input_tail + 1) % APP_INPUT_SIZE;
    if (next == session->input_head)
        session->input_overflow = true;
    else
    {
        session->input[session->input_tail] = (unsigned char)character;
        session->input_tail = next;
    }
    kernel_mutex_unlock(&session->input_lock);
}

static void flush_help(struct app_session *session)
{
    static const char word[] = "help";
    for (unsigned i = 0; i < help_match; i++)
        queue_character(session, word[i]);
    help_match = 0;
}

bool apps_foreground_running(void)
{
    return foreground != NULL;
}

bool apps_attach(uint32_t id)
{
    struct app_session *session = find_session(id);
    if (!session)
    {
        return false;
    }
    set_foreground(session);
    attached = true;
    help_match = 0;
    return true;
}

bool apps_input(int character)
{
    if (!foreground)
    {
        return false;
    }

    struct app_session *session = foreground;

    if (character == 0x03)
    {
        flush_help(session);
        console_write("^C\n");

        if (attached)
        {
            set_foreground(NULL);
            return true;
        }

        bool force = app_cancel_requested(session->id);
        bool requested = force ? app_kill(session->id) : app_cancel(session->id);

        if (!requested || force)
        {
            set_foreground(NULL);
        }

        return true;
    }

    if (character == '\r')
    {
        character = '\n';
    }

    if (character >= 0 && character <= 0xff)
    {
        queue_character(session, character);
        if (character >= 0x20 && character <= 0x7e)
        {
            char echo[] = {(char)character, '\0'};
            console_write(echo);
        }
        else if (character == '\n')
        {
            console_write("\n");
        }
    }

    return true;
}

void apps_poll(void)
{
    for (unsigned i = 0; i < KERNEL_MAX_THREADS; i++)
    {
        struct app_session *session = &sessions[i];
        if (!session->active || thread_exists(session->id))
        {
            continue;
        }
        if (session == foreground)
        {
            set_foreground(NULL);
        }
        session->active = false;
    }
}
