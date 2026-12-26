#include "process.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kernel.h"

#define PROCESS_INPUT_SIZE 32                                          // Foreground input ring capacity.
#define SESSIONS (process_state()->session_list)                       // Active process session array.
#define FOREGROUND (process_state()->foreground)                       // Foreground session pointer.
#define FOREGROUND_GENERATION (process_state()->foreground_generation) // Foreground visibility generation.
#define ATTACHED (process_state()->attached)                           // Whether the foreground session was attached.
#define HELP_MATCH (process_state()->help_match)                       // Matched help shortcut prefix.

/**
 * @brief Output-block nesting state for foreground rendering.
 */
enum process_output_block
{
    PROCESS_OUTPUT_NONE,   // Process state: output none.
    PROCESS_OUTPUT_BLOCK,  // Process state: output block.
    PROCESS_OUTPUT_LOCKED, // Process state: output locked.
};

/**
 * @brief Mutable state for one launched process, held in shared RAM.
 */
struct process_session
{
    const struct process *process;           // Registered process descriptor.
    struct process_context context;          // Invocation context and argument vector.
    char *argv[CONSOLE_MAX_ARGS];            // Argument vector for the invocation.
    struct kernel_mutex input_lock;          // Mutex guarding foreground input state.
    uint32_t id;                             // Unique identifier for this object or scheduler entry.
    unsigned input_head;                     // Next queued input byte to consume.
    unsigned input_tail;                     // Next queued input byte to write.
    char arguments[CONSOLE_LINE_SIZE + 1];   // Session-owned command argument storage.
    unsigned char input[PROCESS_INPUT_SIZE]; // Foreground input ring.
    bool active;                             // Whether the session or shell context is active.
    bool finished;                           // Whether the process entry has returned.
    uint8_t output_block;                    // Current output block mode.
    uint8_t output_depth;                    // Nested output block depth.
    bool input_overflow;                     // Whether queued foreground input overflowed.
};

// The running processes, the foreground one, and `attached` are guarded by the
// console lock.
/**
 * @brief Console-owned process sessions and foreground state.
 */
struct process_registry
{
    struct process_session session_list[KERNEL_MAX_PROCESSES]; // Process sessions indexed by scheduler capacity.
    const struct process *const *apps;                         // Boot-time command descriptors in display order.
    size_t app_count;                                          // Number of registered command descriptors.
    struct process_session *foreground;                        // Session currently owning console input and output.
    uint32_t foreground_generation;                            // Incremented whenever foreground ownership changes.
    bool attached;                                             // Whether foreground ownership came from attach.
    unsigned help_match;                                       // Matched prefix of the foreground help shortcut.
    struct process_context shell_context;                      // Context temporarily installed for a direct shell invocation.
    uint32_t shell_owner;                                      // Scheduler owner of the active shell context.
    bool shell_active;                                         // Whether a shell invocation context is installed.
};

_Static_assert(sizeof(struct process_registry) + 32 <= KERNEL_SHARED_RESERVED_SIZE, "process state must fit in reserved shared RAM");

/**
 * @brief Return the process registry in reserved shared RAM.
 * @returns Result of the operation.
 */
static struct process_registry *process_state(void)
{
    return (struct process_registry *)((uint8_t *)kernel_shared_memory(NULL) - KERNEL_SHARED_RESERVED_SIZE + 32);
}

static struct process_session *find_session(uint32_t id);

/**
 * @brief Install the boot-time command registry in display order.
 * @param apps Array of command descriptors; it must remain valid for the firmware lifetime.
 * @param count Number of descriptors in the array.
 * @returns True when registration succeeds before the scheduler starts.
 */
bool process_register(const struct process *const *apps, size_t count)
{
    if (kernel_started() || (count && !apps))
    {
        return false;
    }

    for (size_t i = 0; i < count; i++)
    {
        if (!apps[i] || !apps[i]->name || !apps[i]->name[0] || !apps[i]->entry)
        {
            return false;
        }

        for (size_t j = 0; j < i; j++)
        {
            if (strcmp(apps[i]->name, apps[j]->name) == 0)
            {
                return false;
            }
        }
    }

    struct process_registry *state = process_state();
    state->apps = apps;
    state->app_count = count;
    return true;
}

/**
 * @brief Atomically read the foreground session pointer.
 * @returns Result of the operation.
 */
static struct process_session *foreground_session(void)
{
    return __atomic_load_n(&FOREGROUND, __ATOMIC_ACQUIRE);
}

/**
 * @brief Check whether a session is currently foreground.
 * @param session Process session to update.
 * @returns True on success or when the condition holds; false otherwise.
 */
static bool output_visible(const struct process_session *session)
{
    return session && foreground_session() == session;
}

/**
 * @brief Resolve the calling process or shell invocation context.
 * @returns Result of the operation.
 */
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

/**
 * @brief Change foreground ownership and advance the visibility generation.
 * @param session Process session to update.
 * @returns None.
 */
static void set_foreground(struct process_session *session)
{
    if (foreground_session() != session)
    {
        __atomic_store_n(&FOREGROUND, session, __ATOMIC_RELEASE);
        kernel_set_foreground_process(session ? session->id : 0);
        FOREGROUND_GENERATION++;
    }
}

/**
 * @brief Find a registered process descriptor by command name.
 * @param name Command or execution-context name.
 * @returns Matching pointer, or NULL when unavailable.
 */
static const struct process *find_process(const char *name)
{
    const struct process_registry *state = process_state();
    for (size_t i = 0; i < state->app_count; i++)
    {
        if (strcmp(state->apps[i]->name, name) == 0)
        {
            return state->apps[i];
        }
    }

    return NULL;
}

/**
 * @brief Find the active process session for a scheduler ID.
 * @param id Object or scheduler identifier.
 * @returns Matching pointer, or NULL when unavailable.
 */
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

/**
 * @brief Route output through the foreground or shell console context.
 * @param session Process session to update.
 * @param text NUL-terminated text.
 * @returns None.
 */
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

/**
 * @brief Copy app arguments into session-owned RAM.
 * @param session Process session to update.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

/**
 * @brief Wait for the published PID, execute an app entry, and run its cleanup hook.
 * @param arg Opaque entry argument.
 * @returns None.
 */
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
    int result = session->process->entry(session->context.argc, session->context.argv);
    if (result)
    {
        kernel_process_exit_code(result);
    }

    if (session->process->cleanup)
    {
        session->process->cleanup();
    }

    session->finished = true;
}

/**
 * @brief Queue one foreground key and flag input overflow.
 * @param session Process session to update.
 * @param character Input character or key code.
 * @returns None.
 */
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

/**
 * @brief Deliver any partially matched help shortcut to the foreground process.
 * @param session Process session to update.
 * @returns None.
 */
static void flush_help(struct process_session *session)
{
    static const char word[] = "help";
    for (unsigned i = 0; i < HELP_MATCH; i++)
    {
        queue_character(session, word[i]);
    }

    HELP_MATCH = 0;
}

/**
 * @brief Check whether a command has an executable entry.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_known(const char *name)
{
    const struct process *process = find_process(name);
    return process && process->entry;
}

/**
 * @brief Check whether a command runs directly in the console.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_shell(const char *name)
{
    const struct process *process = find_process(name);
    return process && process->entry && process->shell;
}

/**
 * @brief Return a command name in registry order, or NULL after the last command.
 * @param index Zero-based index.
 * @returns Matching pointer, or NULL when unavailable.
 */
const char *process_name_at(unsigned index)
{
    const struct process_registry *state = process_state();
    return index < state->app_count ? state->apps[index]->name : NULL;
}

/**
 * @brief Invoke a registered entry in the calling process without allocating another PID.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param result Optional destination for an invocation result.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

/**
 * @brief List all active command names and their help text.
 * @returns None.
 */
void process_help(void)
{
    const struct process_registry *state = process_state();
    console_write("Available processes:\n");
    for (size_t i = 0; i < state->app_count; i++)
    {
        console_printf("  %-8s %s\n", state->apps[i]->name, state->apps[i]->help);
    }
}

/**
 * @brief Describe a registered command and print its usage.
 * @param name Command or execution-context name.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_describe(const char *name)
{
    const struct process *process = find_process(name);
    if (!process)
    {
        return false;
    }

    console_printf("%s: %s\n", process->name, process->help);
    if (process->usage)
    {
        console_write(process->usage);
    }

    if (process->shell)
    {
        console_write(BRIGHT BLUE "Runs directly in the console.\n" RESET);
    }

    return true;
}

/**
 * @brief Copy the original command line of an active process.
 * @param id Object or scheduler identifier.
 * @param text NUL-terminated text.
 * @param size Size in bytes.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

/**
 * @brief Parse a nonnegative decimal integer with overflow checking.
 * @param text NUL-terminated text.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

    *id = value;
    return true;
}

/**
 * @brief Consume an optional leading --stack argument and validate its size.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param stack_size Stack size in bytes.
 * @returns Number of consumed arguments, zero when absent, or -1 when invalid.
 */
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

/**
 * @brief Begin a nested, atomic foreground output block.
 * @returns None.
 */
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

/**
 * @brief End one nested foreground output block.
 * @returns None.
 */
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

/**
 * @brief Write a kernel message under the current process or shell command name.
 * @param severity Severity of the message.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
void process_message(enum severity severity, const char *format, ...)
{
    struct process_context *context = current_context();
    const char *name = context && context->session ? context->session->process->name : context && context->argc > 0 ? context->argv[0]
                                                                                                                    : "console";
    va_list args;
    va_start(args, format);
    kernel_messagev(name, severity, format, args);
    process_printv(format, args);
    process_print("\n");
    va_end(args);
}

/**
 * @brief Print text when the calling process is visible or runs in the console.
 * @param text NUL-terminated text.
 * @returns None.
 */
void process_print(const char *text)
{
    struct process_context *context = current_context();
    if (!context && process_current_id())
    {
        return;
    }

    write_session_text(context ? context->session : NULL, text);
}

/**
 * @brief Check foreground visibility and optionally return its generation.
 * @param generation Optional visibility generation output.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_visible(uint32_t *generation)
{
    struct process_context *context = current_context();
    if (!context || !context->session)
    {
        if (generation)
        {
            *generation = FOREGROUND_GENERATION;
        }

        return true;
    }

    console_lock();
    bool visible = FOREGROUND == context->session;
    if (generation)
    {
        *generation = FOREGROUND_GENERATION;
    }

    console_unlock();
    return visible;
}

/**
 * @brief Format and print process output only when it is visible.
 * @param format printf-style format string.
 * @param args Values for the format string.
 * @returns None.
 */
void process_printv(const char *format, va_list args)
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
    int length = vsnprintf(text, sizeof text, format, args);
    if (length < 0 || (size_t)length >= sizeof text)
    {
        write_session_text(session, "process: output too long\n");
        return;
    }

    write_session_text(session, text);
}

/**
 * @brief Format and print process output only when it is visible.
 * @param format printf-style format string.
 * @param ... Values for the format string.
 * @returns None.
 */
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

/**
 * @brief Read a queued foreground key, or report empty or overflowed input.
 * @returns Key code, -1 when empty, or -2 when input overflowed.
 */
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

/**
 * @brief Sleep in the scheduler without busy-waiting in the SDK.
 * @param milliseconds Milliseconds supplied by the caller.
 * @returns None.
 */
void process_sleep(uint32_t milliseconds)
{
    thread_sleep(milliseconds);
}

/**
 * @brief Return the current app session ID, or zero for shell context.
 * @returns Current app session ID, or zero in direct shell context.
 */
uint32_t process_id(void)
{
    struct process_context *context = current_context();
    return context && context->session ? context->session->id : 0;
}

/**
 * @brief Check whether an ID identifies a kernel idle thread.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_is_idle(uint32_t id)
{
    return kernel_is_idle(id);
}

/**
 * @brief Format process arguments for logs or console output.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param text NUL-terminated text.
 * @param size Size in bytes.
 * @returns None.
 */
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

/**
 * @brief Launch a registered process with its default stack size.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param is_foreground Is foreground supplied by the caller.
 * @param from_console Whether the caller is the console and may print failures.
 * @returns Result of the operation.
 */
uint32_t process_launch(const char *name, int argc, char **argv, bool is_foreground, bool from_console)
{
    return process_launch_sized(name, argc, argv, is_foreground, from_console, 0);
}

/**
 * @brief Launch a process with copied arguments and an optional stack override.
 * @param name Command or execution-context name.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @param is_foreground Is foreground supplied by the caller.
 * @param from_console Whether the caller is the console and may print failures.
 * @param stack_size Stack size in bytes.
 * @returns Result of the operation.
 */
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
            struct process_session *session = &SESSIONS[i];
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

                if (FOREGROUND == session)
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
        struct process_session *session = &SESSIONS[i];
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
            ATTACHED = false;
            HELP_MATCH = 0;
        }

        return session->id;
    }

    if (from_console)
    {
        console_write("no process session available\n");
    }

    return 0;
}

/**
 * @brief Dispatch a console command to a shell or foreground process.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @returns True on success or when the condition holds; false otherwise.
 */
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

/**
 * @brief Return whether a process currently owns foreground input.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_foreground_running(void)
{
    return FOREGROUND != NULL;
}

/**
 * @brief Bring a background process to the foreground.
 * @param id Object or scheduler identifier.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_attach(uint32_t id)
{
    struct process_session *session = find_session(id);
    if (!session || !process_exists(id))
    {
        return false;
    }

    set_foreground(session);
    ATTACHED = true;
    HELP_MATCH = 0;
    return true;
}

/**
 * @brief Route a key to the foreground process or handle cancellation and detachment.
 * @param character Input character or key code.
 * @returns True on success or when the condition holds; false otherwise.
 */
bool process_input(int character)
{
    if (!FOREGROUND)
    {
        return false;
    }

    struct process_session *session = FOREGROUND;

    if (character == 0x03)
    {
        flush_help(session);
        console_write("^C\n");

        if (ATTACHED)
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

/**
 * @brief Reclaim completed sessions and restore the console prompt as needed.
 * @returns None.
 */
void process_poll(void)
{
    for (unsigned i = 0; i < KERNEL_MAX_PROCESSES; i++)
    {
        struct process_session *session = &SESSIONS[i];
        if (!session->active)
        {
            continue;
        }

        if (session->finished && session == FOREGROUND)
        {
            set_foreground(NULL);
        }

        if (!process_exists(session->id))
        {
            if (session == FOREGROUND)
            {
                set_foreground(NULL);
            }

            session->active = false;
        }
    }
}
