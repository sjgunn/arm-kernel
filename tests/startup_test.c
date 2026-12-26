#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/startup.c"

#define main startup_main
#include "../src/apps/system/startup.c"
#undef main

#define LEGACY_SECTOR 0
#define CONFIG_SECTOR 1

static uint8_t flash[2][4096] __attribute__((aligned(8)));
static bool privileged = true, service = true, fail_write;
static unsigned writes, launched, invoked, messages;
static uint32_t now_ticks, next_pid = 42, live_pid, last_pid;
static enum process_exit_reason exit_reason;
static char output[2048], launched_name[32], launched_arg[32], invoked_name[32], invoked_arg[32];
static char message[8][160];
static enum severity severity[8];

bool arch_privileged(void)
{
    return privileged;
}

const struct startup_image *startup_flash_image(void)
{
    return (const struct startup_image *)flash[CONFIG_SECTOR];
}

bool startup_flash_write(struct startup_image *image)
{
    writes++;
    if (fail_write)
    {
        return false;
    }

    memset(flash[CONFIG_SECTOR], 0xff, sizeof flash[CONFIG_SECTOR]);
    memcpy(flash[CONFIG_SECTOR], image, sizeof *image);
    return true;
}

bool process_parse_int(const char *text, uint32_t *value)
{
    if (!text || !*text)
    {
        return false;
    }

    uint32_t parsed = 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }

        unsigned digit = (unsigned)(*text - '0');
        if (parsed > (UINT32_MAX - digit) / 10)
        {
            return false;
        }

        parsed = parsed * 10 + digit;
    }

    *value = parsed;
    return true;
}

bool process_known(const char *name)
{
    return strcmp(name, "counter") == 0 || strcmp(name, "help") == 0 || strcmp(name, "startup") == 0;
}

bool process_shell(const char *name)
{
    return strcmp(name, "help") == 0 || strcmp(name, "startup") == 0;
}

uint32_t process_launch(const char *name, int argc, char **argv, bool foreground, bool from_console)
{
    assert(!foreground && from_console && argc >= 1);
    snprintf(launched_name, sizeof launched_name, "%s", name);
    snprintf(launched_arg, sizeof launched_arg, "%s", argc > 1 ? argv[1] : "");
    launched++;
    live_pid = next_pid++;
    last_pid = live_pid;
    exit_reason = PROCESS_EXIT_UNKNOWN;
    return live_pid;
}

bool process_exists(uint32_t id)
{
    return id && id == live_pid;
}

bool process_kill(uint32_t id)
{
    if (!process_exists(id))
    {
        return false;
    }

    live_pid = 0;
    return true;
}

uint32_t kernel_ticks(void)
{
    return now_ticks;
}

enum process_exit_reason kernel_process_exit_reason(uint32_t id)
{
    return id && id == last_pid ? exit_reason : PROCESS_EXIT_UNKNOWN;
}

bool process_invoke(const char *name, int argc, char **argv, int *result)
{
    assert(argc >= 1);
    snprintf(invoked_name, sizeof invoked_name, "%s", name);
    snprintf(invoked_arg, sizeof invoked_arg, "%s", argc > 1 ? argv[1] : "");
    invoked++;
    *result = 0;
    return true;
}

void kernel_message(const char *category, enum severity level, const char *format, ...)
{
    assert(strcmp(category, "startup") == 0 && messages < sizeof message / sizeof message[0]);
    severity[messages] = level;
    va_list args;
    va_start(args, format);
    vsnprintf(message[messages++], sizeof message[0], format, args);
    va_end(args);
}

uint32_t process_current_id(void)
{
    return 1;
}

bool kernel_process_service(uint32_t id)
{
    assert(id == 1);
    return service;
}

void process_print(const char *text)
{
    assert(strlen(output) + strlen(text) < sizeof output);
    strcat(output, text);
}

void process_printf(const char *format, ...)
{
    size_t used = strlen(output);
    va_list args;
    va_start(args, format);
    int length = vsnprintf(output + used, sizeof output - used, format, args);
    va_end(args);
    assert(length >= 0 && (size_t)length < sizeof output - used);
}

static void clear_output(void)
{
    output[0] = '\0';
}

static unsigned visible_width(const char *line)
{
    unsigned width = 0;
    for (; *line && *line != '\n'; line++)
    {
        if (*line == '\x1b' && line[1] == '[')
        {
            line++;
            while (line[1] && (unsigned char)line[1] < 0x40)
            {
                line++;
            }

            if (line[1])
            {
                line++;
            }
        }

        else if (((unsigned char)*line & 0xc0) != 0x80)
        {
            width++;
        }
    }

    return width;
}

static void reload(void)
{
    loaded = ran = false;
    memset(&config, 0, sizeof config);
    memset(&pending, 0, sizeof pending);
}

static void reset(void)
{
    memset(flash, 0xff, sizeof flash);
    reload();
    privileged = service = true;
    fail_write = false;
    writes = launched = invoked = messages = 0;
    now_ticks = 0;
    next_pid = 42;
    live_pid = 0;
    last_pid = 0;
    exit_reason = PROCESS_EXIT_UNKNOWN;
    clear_output();
}

int main(void)
{
    reset();
    assert(startup_init() && !startup_count() && !messages);
    char *counter[] = {"counter", "100"};
    unsigned index = 99;
    assert(startup_add(2, counter, &index) == STARTUP_OK && index == 0 && writes == 1);
    struct startup_entry entry;
    assert(startup_get(0, &entry) && entry.enabled && strcmp(entry.command, "counter 100") == 0);
    assert(startup_enable(0, false) == STARTUP_OK && writes == 2);
    assert(startup_get(0, &entry) && !entry.enabled);
    assert(startup_enable(0, false) == STARTUP_OK && writes == 2);
    reload();
    assert(startup_init() && startup_get(0, &entry) && !entry.enabled);
    assert(startup_enable(0, true) == STARTUP_OK && writes == 3);
    assert(startup_get(0, &entry) && entry.enabled);

    char *help[] = {"help", "top"};
    assert(startup_add(2, help, &index) == STARTUP_OK && index == 1);
    startup_run();
    assert(launched == 1 && strcmp(launched_name, "counter") == 0 && strcmp(launched_arg, "100") == 0);
    assert(invoked == 1 && strcmp(invoked_name, "help") == 0 && strcmp(invoked_arg, "top") == 0);
    assert(messages == 1 && strstr(message[0], "Started help top (console)"));
    startup_run();
    assert(launched == 1 && invoked == 1);

    assert(startup_delete(0) == STARTUP_OK);
    assert(!startup_get(0, &entry) && startup_get(1, &entry));
    assert(startup_add(2, counter, &index) == STARTUP_OK && index == 0);
    assert(startup_delete(15) == STARTUP_NOT_FOUND);
    assert(startup_enable(15, true) == STARTUP_NOT_FOUND);

    reset();
    assert(startup_add(2, counter, &index) == STARTUP_OK);
    unsigned before = writes;
    fail_write = true;
    assert(startup_enable(0, false) == STARTUP_FLASH_ERROR && writes == before + 1);
    assert(startup_get(0, &entry) && entry.enabled);
    reload();
    assert(startup_init() && startup_get(0, &entry) && entry.enabled);
    fail_write = false;
    assert(startup_enable(0, false) == STARTUP_OK);
    flash[CONFIG_SECTOR][offsetof(struct startup_image, crc)] ^= 1;
    reload();
    assert(startup_init() && !startup_get(0, &entry));
    assert(messages == 1 && severity[0] == SEVERITY_WARNING);

    reset();
    assert(startup_add(2, counter, &index) == STARTUP_OK);
    memcpy(flash[LEGACY_SECTOR], flash[CONFIG_SECTOR], sizeof flash[LEGACY_SECTOR]);
    struct startup_image *legacy = (struct startup_image *)flash[LEGACY_SECTOR];
    legacy->generation = 1000;
    legacy->crc = startup_crc(legacy);
    assert(startup_delete(0) == STARTUP_OK);
    reload();
    assert(startup_init() && !startup_get(0, &entry) && !messages);
    assert(startup_valid((const struct startup_image *)flash[LEGACY_SECTOR]));

    reset();
    assert(startup_init());
    for (unsigned i = 0; i < STARTUP_MAX_ENTRIES; i++)
    {
        assert(startup_add(2, counter, &index) == STARTUP_OK && index == i);
    }

    assert(startup_add(2, counter, &index) == STARTUP_FULL);
    assert(startup_delete(4) == STARTUP_OK);
    assert(startup_add(2, counter, &index) == STARTUP_OK && index == 4);
    char *invalid[] = {"missing"};
    char *recursive[] = {"startup"};
    assert(startup_add(1, invalid, &index) == STARTUP_INVALID);
    assert(startup_add(1, recursive, &index) == STARTUP_INVALID);
    char long_arg[STARTUP_COMMAND_SIZE + 1];
    memset(long_arg, 'x', sizeof long_arg);
    long_arg[sizeof long_arg - 1] = '\0';
    char *long_command[] = {"counter", long_arg};
    assert(startup_add(2, long_command, &index) == STARTUP_INVALID);
    char exact_arg[STARTUP_COMMAND_SIZE - (sizeof "counter " - 1)];
    memset(exact_arg, 'x', sizeof exact_arg);
    exact_arg[sizeof exact_arg - 1] = '\0';
    char *exact_command[] = {"counter", exact_arg};
    assert(startup_delete(0) == STARTUP_OK);
    assert(startup_add(2, exact_command, &index) == STARTUP_OK);
    assert(startup_get(index, &entry) && strlen(entry.command) == CONSOLE_LINE_SIZE);

    reset();
    assert(startup_add_with_restart(2, counter, true, &index) == STARTUP_OK);
    assert(startup_get(index, &entry) && entry.restart);
    startup_run();
    assert(launched == 1 && runtime[index].pid == 42);
    live_pid = 0;
    exit_reason = PROCESS_EXIT_CRASHED;
    startup_poll();
    assert(launched == 2 && runtime[index].crashes == 1);
    for (unsigned crash = 2; crash <= STARTUP_RESTART_LIMIT; crash++)
    {
        live_pid = 0;
        exit_reason = PROCESS_EXIT_CRASHED;
        unsigned before = launched;
        startup_poll();
        assert(launched == before && runtime[index].retrying);
        uint32_t delay = restart_delays[crash - 1];
        now_ticks += delay - 1;
        startup_poll();
        assert(launched == before);
        now_ticks++;
        startup_poll();
        assert(launched == before + 1 && runtime[index].crashes == crash);
    }

    live_pid = 0;
    exit_reason = PROCESS_EXIT_CRASHED;
    unsigned before_limit = launched;
    startup_poll();
    assert(launched == before_limit && !runtime[index].retrying);
    assert(strstr(message[messages - 1], "Restart limit reached"));

    reset();
    char *list[] = {"startup"};
    assert(app_startup.entry(1, list) == EXIT_SUCCESS && strstr(output, "INDEX") && strstr(output, "COMMAND") && strstr(output, "ENABLED") && strstr(output, "RESTART"));
    for (const char *line = output; *line; line = strchr(line, '\n') + 1)
    {
        if (visible_width(line))
        {
            assert(visible_width(line) == 128);
        }

        if (!strchr(line, '\n'))
        {
            break;
        }
    }

    clear_output();
    char *add[] = {"startup", "--add", "--restart", "1", "counter", "100"};
    assert(app_startup.entry(6, add) == EXIT_SUCCESS && strstr(output, "index 0"));
    assert(startup_get(0, &entry) && entry.restart);
    clear_output();
    char *restart[] = {"startup", "--restart", "0", "0"};
    assert(app_startup.entry(4, restart) == EXIT_SUCCESS && strstr(output, "restart 0"));
    assert(startup_get(0, &entry) && !entry.restart);
    clear_output();
    char *restart_on[] = {"startup", "--restart", "0", "1"};
    assert(app_startup.entry(4, restart_on) == EXIT_SUCCESS && startup_get(0, &entry) && entry.restart);
    clear_output();
    char *disable[] = {"startup", "--disable", "0"};
    assert(app_startup.entry(3, disable) == EXIT_SUCCESS && strstr(output, "disabled"));
    clear_output();
    assert(app_startup.entry(1, list) == EXIT_SUCCESS && strstr(output, "counter 100") && strstr(output, "No"));
    clear_output();
    char *enable[] = {"startup", "--enable", "0"};
    assert(app_startup.entry(3, enable) == EXIT_SUCCESS && strstr(output, "enabled"));
    clear_output();
    char *remove[] = {"startup", "--delete", "0"};
    assert(app_startup.entry(3, remove) == EXIT_SUCCESS && strstr(output, "deleted"));
    clear_output();
    char *bad[] = {"startup", "--delete", "16"};
    assert(app_startup.entry(3, bad) == EXIT_FAILURE && strstr(output, "invalid"));
    clear_output();
    reset();
    char *command_arg[] = {"startup", "--add", "counter", "--restart", "1"};
    assert(app_startup.entry(5, command_arg) == EXIT_SUCCESS);
    assert(startup_get(0, &entry) && !entry.restart && strcmp(entry.command, "counter --restart 1") == 0);
    char *missing_command[] = {"startup", "--add", "--restart", "1"};
    assert(app_startup.entry(4, missing_command) == EXIT_FAILURE);
    service = false;
    assert(app_startup.entry(1, list) == EXIT_FAILURE && strstr(output, "console"));

    privileged = false;
    assert(!startup_init() && startup_add(2, counter, &index) == STARTUP_DENIED);
    puts("startup tests passed");
}
