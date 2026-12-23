#include "process.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kernel.h"

#define PROCESS_INPUT_SIZE 32

enum process_output_block
{
    PROCESS_OUTPUT_NONE,
    PROCESS_OUTPUT_BLOCK,
    PROCESS_OUTPUT_LOCKED,
};

struct process_session
{
    const struct process *process;
    struct process_context context;
    char *argv[CONSOLE_MAX_ARGS];
    struct kernel_mutex input_lock;
    uint32_t id;
    int exit_code;
    unsigned input_head;
    unsigned input_tail;
    char arguments[CONSOLE_LINE_SIZE + 1];
    unsigned char input[PROCESS_INPUT_SIZE];
    bool active;
    bool finished;
    uint8_t output_block;
    uint8_t output_depth;
    bool input_overflow;
};

// The running processes, the foreground one, and `attached` are guarded by the
// console lock.
struct process_registry
{
    struct process_session session_list[KERNEL_MAX_PROCESSES];
    struct process_session *foreground;
    uint32_t foreground_generation;
    bool attached;
    unsigned help_match;
    struct process_context shell_context;
    uint32_t shell_owner;
    bool shell_active;
};

_Static_assert(sizeof(struct process_registry) + 32 <= KERNEL_SHARED_RESERVED_SIZE, "process state must fit in reserved shared RAM");

static struct process_registry *process_state(void)
{
    return (struct process_registry *)((uint8_t *)kernel_shared_memory(NULL) - KERNEL_SHARED_RESERVED_SIZE + 32);
}

#define sessions (process_state()->session_list)
#define foreground (process_state()->foreground)
#define foreground_generation (process_state()->foreground_generation)
#define attached (process_state()->attached)
#define help_match (process_state()->help_match)

static const struct process *const processes[] = {
    &app_help,
    &app_top,
    &app_usbboot,
    &app_reboot,
    &app_dmesg,
    &app_kill,
    &app_bench,
    &app_run,
    &app_attach,
    &app_test,
    &app_counter,
    &app_shared,
    &app_watch,
};

static struct process_session *find_session(uint32_t id);

static struct process_session *foreground_session(void)
{
    return __atomic_load_n(&foreground, __ATOMIC_ACQUIRE);
}

static bool output_visible(const struct process_session *session)
{
    return session && foreground_session() == session;
}

static struct process_context *current_context(void)
{
    uint32_t id = process_current_id();
    struct process_registry *state = process_state();
    if (state->shell_active && state->shell_owner == id)
    {
        return &state->shell_context;
    }

    struct process_session *session = find_session(id);
    if (session)
    {
        return &session->context;
    }

    return NULL;
}

bool process_exit_code(uint32_t id, int *code)
{
    if (!code)
    {
        return false;
    }

    struct process_registry *state = process_state();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (state->session_list[i].id == id && state->session_list[i].finished)
        {
            *code = state->session_list[i].exit_code;
            return true;
        }
    }

    return false;
}

static void set_foreground(struct process_session *session)
{
    if (foreground_session() != session)
    {
        __atomic_store_n(&foreground, session, __ATOMIC_RELEASE);
        foreground_generation++;
    }
}

static const struct process *find_process(const char *name)
{
    for (size_t i = 0; i < sizeof processes / sizeof processes[0]; i++)
    {
        if (strcmp(processes[i]->name, name) == 0)
        {
            return processes[i];
        }
    }

    return NULL;
}

bool process_known(const char *name)
{
    const struct process *process = find_process(name);
    return process && process->entry;
}

bool process_invoke(const char *name, int argc, char **argv, int *result)
{
    const struct process *process = find_process(name);
    if (!process || !process->entry)
    {
        return false;
    }

    struct process_registry *state = process_state();
    struct process_context previous = state->shell_context;
    uint32_t owner = state->shell_owner;
    bool active = state->shell_active;
    if (process->shell)
    {
        state->shell_context = (struct process_context){.argc = argc, .argv = argv};
        state->shell_owner = process_current_id();
        state->shell_active = true;
    }

    int code = process->entry(argc, argv);
    if (process->cleanup)
    {
        process->cleanup();
    }

    if (process->shell)
    {
        state->shell_context = previous;
        state->shell_owner = owner;
        state->shell_active = active;
    }

    if (result)
    {
        *result = code;
    }

    return true;
}

void process_help(void)
{
    console_write("processes:\n");
    for (size_t i = 0; i < sizeof processes / sizeof processes[0]; i++)
    {
        size_t stack = processes[i]->stack_size ? processes[i]->stack_size : KERNEL_STACK_SIZE;
        console_printf("  %-8s %s\n", processes[i]->name, processes[i]->help, (unsigned long)stack);
    }

    console_write("Use <process> [args] in the foreground; Ctrl-C stops it.\n");
    console_write("Use run <process> [args] in the background; attach <pid> brings it back.\n");
    console_write("Use kill [-9] <pid> to request or force a stop.\n");
    console_write("Use help <process> for details.\n");
}

bool process_describe(const char *name)
{
    const struct process *process = find_process(name);
    if (!process)
    {
        return false;
    }

    size_t stack = process->stack_size ? process->stack_size : KERNEL_STACK_SIZE;
    console_printf("%s: %s\n", process->name, process->help, (unsigned long)stack);
    if (process->usage)
    {
        console_write(process->usage);
    }

    if (process->shell)
    {
        console_write("Runs directly in the console.\n");
    }

    else
    {
        console_write("Foreground: Ctrl-C stops it.\n");
    }

    return true;
}

// The running process whose thread has this ID, or NULL.
static struct process_session *find_session(uint32_t id)
{
    if (!id)
    {
        return NULL;
    }

    struct process_registry *state = process_state();
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        if (state->session_list[i].active && state->session_list[i].id == id)
        {
            return &state->session_list[i];
        }
    }

    return NULL;
}

bool process_command_line(uint32_t id, char *text, size_t size)
{
    const struct process_session *session = find_session(id);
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

bool process_parse_int(const char *text, uint32_t *id)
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

int process_stack_args(int argc, char **argv, size_t *stack_size)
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
    {
        return -1;
    }

    for (; *p; p++)
    {
        if (*p < '0' || *p > '9')
        {
            return -1;
        }

        unsigned digit = (unsigned)(*p - '0');
        if (n > ((KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD) - digit) / 10)
        {
            return -1;
        }

        n = n * 10 + digit;
    }

    if (n < 128 || n > KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD)
    {
        return -1;
    }

    *stack_size = n;
    return 2;
}

// Print for a process. Background output never takes the console lock.
static void write_session_text(struct process_session *session, const char *text)
{
    if (!session)
    {
        // A shell process that the console thread is running directly. That
        // thread holds the console lock already.
        console_write(text);
        return;
    }

    if (session->output_block == PROCESS_OUTPUT_LOCKED)
    {
        if (output_visible(session))
        {
            console_write(text);
        }

        return;
    }

    if (!output_visible(session))
    {
        return;
    }

    console_lock();
    if (!output_visible(session))
    {
        console_unlock();
        return;
    }

    if (session->output_block == PROCESS_OUTPUT_BLOCK)
    {
        session->output_block = PROCESS_OUTPUT_LOCKED;
        console_write(text);
        return;
    }

    console_write(text);
    console_unlock();
}

void process_print_begin(void)
{
    struct process_context *context = current_context();
    if (context && context->session)
    {
        struct process_session *session = context->session;
        if (session->output_depth)
        {
            session->output_depth++;
            return;
        }

        session->output_depth = 1;
        session->output_block = PROCESS_OUTPUT_BLOCK;
        if (output_visible(session))
        {
            console_lock();
            if (output_visible(session))
            {
                session->output_block = PROCESS_OUTPUT_LOCKED;
            }

            else
            {
                console_unlock();
            }
        }
    }
}

void process_print_end(void)
{
    struct process_context *context = current_context();
    if (context && context->session)
    {
        struct process_session *session = context->session;
        if (!session->output_depth || --session->output_depth)
        {
            return;
        }

        if (session->output_block == PROCESS_OUTPUT_LOCKED)
        {
            console_unlock();
        }

        session->output_block = PROCESS_OUTPUT_NONE;
    }
}

void process_message(enum severity severity, const char *format, ...)
{
    struct process_context *context = current_context();
    const char *name = context && context->session ? context->session->process->name : context && context->argc > 0 ? context->argv[0]
                                                                                                                    : "console";
    va_list args;
    va_start(args, format);
    kernel_messagev(name, severity, format, args);
    va_end(args);
}

void process_print(const char *text)
{
    struct process_context *context = current_context();
    if (!context && process_current_id())
    {
        return;
    }

    write_session_text(context ? context->session : NULL, text);
}

bool process_visible(uint32_t *generation)
{
    struct process_context *context = current_context();
    if (!context || !context->session)
    {
        if (generation)
        {
            *generation = foreground_generation;
        }

        return true;
    }

    console_lock();
    bool visible = foreground == context->session;
    if (generation)
    {
        *generation = foreground_generation;
    }

    console_unlock();
    return visible;
}

void process_printf(const char *format, ...)
{
    struct process_context *context = current_context();
    if (!context && process_current_id())
    {
        return;
    }

    struct process_session *session = context ? context->session : NULL;
    if (session && session->output_block != PROCESS_OUTPUT_LOCKED && !output_visible(session))
    {
        return;
    }

    char text[384];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof text)
    {
        write_session_text(session, "process: output too long\n");
        return;
    }

    write_session_text(session, text);
}

int process_getchar(void)
{
    struct process_context *context = current_context();
    struct process_session *session = context ? context->session : NULL;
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
        session->input_head = (session->input_head + 1) % PROCESS_INPUT_SIZE;
    }

    kernel_mutex_unlock(&session->input_lock);
    return character;
}

void process_sleep(uint32_t milliseconds)
{
    thread_sleep(milliseconds);
}

uint32_t process_id(void)
{
    struct process_context *context = current_context();
    return context && context->session ? context->session->id : 0;
}

bool process_is_idle(uint32_t id)
{
    return kernel_is_idle(id);
}

static bool copy_arguments(struct process_session *session, int argc, char **argv)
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

void process_format_args(int argc, char **argv, char *text, size_t size)
{
    if (!size)
    {
        return;
    }

    text[0] = '\0';
    const char *prefix = argc > 1 ? "args" : "no args";
    size_t used = strlen(prefix);
    if (used >= size)
    {
        used = size - 1;
    }

    memcpy(text, prefix, used);
    text[used] = '\0';
    for (int i = 1; i < argc && used < size - 1; i++)
    {
        text[used++] = ' ';
        size_t length = strlen(argv[i]);
        if (length > size - 1 - used)
        {
            length = size - 1 - used;
        }

        memcpy(text + used, argv[i], length);
        used += length;
        text[used] = '\0';
    }
}

static void process_entry(void *arg)
{
    struct process_session *session = arg;
    while (!__atomic_load_n(&session->id, __ATOMIC_ACQUIRE))
    {
        thread_yield();
    }

    // char arguments[CONSOLE_LINE_SIZE + sizeof "args "];
    // process_format_args(session->context.argc, session->context.argv, arguments, sizeof arguments);
    // kernel_message("process", SEVERITY_NORMAL, "started %s (pid %lu) with %s",
    //                session->process->name, (unsigned long)process_current_id(), arguments);
    session->exit_code = session->process->entry(session->context.argc, session->context.argv);
    if (session->process->cleanup)
    {
        session->process->cleanup();
    }

    session->finished = true;
}

uint32_t process_launch(const char *name, int argc, char **argv, bool is_foreground, bool from_console)
{
    return process_launch_sized(name, argc, argv, is_foreground, from_console, 0);
}

uint32_t process_launch_sized(const char *name, int argc, char **argv, bool is_foreground, bool from_console, size_t stack_size)
{
    if (argc < 1 || (is_foreground && !from_console))
    {
        return 0;
    }

    if (argc > CONSOLE_MAX_ARGS)
    {
        if (from_console)
        {
            console_write("too many process arguments\n");
        }

        return 0;
    }

    const struct process *process = find_process(name);
    if (!process)
    {
        if (from_console)
        {
            console_printf("unknown process: %s (try help)\n", name);
        }

        return 0;
    }

    if (process->singleton)
    {
        for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
        {
            struct process_session *session = &sessions[i];
            if (session->active && session->process == process)
            {
                if (process_exists(session->id))
                {
                    if (from_console)
                    {
                        console_printf("%s: already running\n", name);
                    }

                    return 0;
                }

                if (foreground == session)
                {
                    set_foreground(NULL);
                }

                session->active = false;
            }
        }
    }

    if (!stack_size && argc > 1)
    {
        int consumed = process_stack_args(argc - 1, argv + 1, &stack_size);
        if (consumed < 0)
        {
            if (from_console)
            {
                console_printf("usage: --stack <128-%u bytes>\n", KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD);
            }

            return 0;
        }

        if (consumed)
        {
            for (int i = 1; i < argc - consumed; i++)
            {
                argv[i] = argv[i + consumed];
            }

            argc -= consumed;
        }
    }

    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct process_session *session = &sessions[i];
        if (session->active)
        {
            continue;
        }

        memset(session, 0, sizeof *session);
        if (!copy_arguments(session, argc, argv))
        {
            if (from_console)
            {
                console_write("process arguments too long\n");
            }

            return 0;
        }

        session->process = process;
        session->context.argc = argc;
        session->context.argv = session->argv;
        session->context.session = session;
        session->active = true;
        if (!stack_size)
        {
            stack_size = process->stack_size ? process->stack_size : KERNEL_STACK_SIZE;
        }

        uint32_t id = process_create_sized(process->name, process_entry, session, stack_size);
        if (!id)
        {
            session->active = false;
            if (from_console)
            {
                console_write("could not start process (no process slot or arena memory)\n");
            }

            return 0;
        }

        __atomic_store_n(&session->id, id, __ATOMIC_RELEASE);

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
        console_write("no process session available\n");
    }

    return 0;
}

bool process_command(int argc, char **argv)
{
    const struct process *process = find_process(argv[0]);
    if (!process)
    {
        return false;
    }

    if (process->shell)
    {
        struct process_registry *state = process_state();
        struct process_context previous = state->shell_context;
        uint32_t owner = state->shell_owner;
        bool active = state->shell_active;
        state->shell_context = (struct process_context){.argc = argc, .argv = argv};
        state->shell_owner = process_current_id();
        state->shell_active = true;
        process->entry(argc, argv);
        if (process->cleanup)
        {
            process->cleanup();
        }

        state->shell_context = previous;
        state->shell_owner = owner;
        state->shell_active = active;
    }

    else
    {
        size_t stack = 0;
        int consumed = process_stack_args(argc - 1, argv + 1, &stack);
        if (consumed < 0)
        {
            console_printf("usage: --stack <128-%u bytes>\n", KERNEL_ARENA_SIZE - KERNEL_ARENA_GUARD);
            return true;
        }

        if (consumed)
        {
            for (int i = 1; i < argc - consumed; i++)
            {
                argv[i] = argv[i + consumed];
            }

            argc -= consumed;
        }

        if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "help") == 0))
        {
            process_describe(process->name);
            return true;
        }

        process_launch_sized(process->name, argc, argv, true, true, stack);
    }

    return true;
}

static void queue_character(struct process_session *session, int character)
{
    kernel_mutex_lock(&session->input_lock);
    unsigned next = (session->input_tail + 1) % PROCESS_INPUT_SIZE;
    if (next == session->input_head)
    {
        session->input_overflow = true;
    }

    else
    {
        session->input[session->input_tail] = (unsigned char)character;
        session->input_tail = next;
    }

    kernel_mutex_unlock(&session->input_lock);
}

static void flush_help(struct process_session *session)
{
    static const char word[] = "help";
    for (unsigned i = 0; i < help_match; i++)
    {
        queue_character(session, word[i]);
    }

    help_match = 0;
}

bool process_foreground_running(void)
{
    return foreground != NULL;
}

bool process_attach(uint32_t id)
{
    struct process_session *session = find_session(id);
    if (!session || !process_exists(id))
    {
        return false;
    }

    set_foreground(session);
    attached = true;
    help_match = 0;
    return true;
}

bool process_input(int character)
{
    if (!foreground)
    {
        return false;
    }

    struct process_session *session = foreground;

    if (character == 0x03)
    {
        flush_help(session);
        console_write("^C\n");

        if (attached)
        {
            set_foreground(NULL);
            return true;
        }

        bool force = process_cancel_requested(session->id);
        bool requested = force ? process_kill(session->id) : process_cancel(session->id);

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

void process_poll(void)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct process_session *session = &sessions[i];
        if (!session->active)
        {
            continue;
        }

        if (session->finished && session == foreground)
        {
            set_foreground(NULL);
        }

        if (!thread_exists(session->id))
        {
            if (session == foreground)
            {
                set_foreground(NULL);
            }

            session->active = false;
        }
    }
}
