#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../process.h"
#include "../kernel.h"

struct task_table
{
    struct thread_info info[KERNEL_MAX_THREAD_INFO];
    uint32_t shown_id[KERNEL_MAX_THREAD_INFO];
    uint64_t shown_cpu_us[KERNEL_MAX_THREAD_INFO][KERNEL_CORES];
    uint32_t shown_at_tick;
    uint64_t shown_idle_us[KERNEL_CORES];
    struct kernel_load load;
    struct cpu_info cpu;
    unsigned count;
    unsigned drawn_count;
    uint32_t generation;
    bool cpu_known;
    bool drawn;
};

#define BAR_WIDTH 40
#define CPU_BAR_WIDTH 50
#define TABLE_WIDTH 128
#define TABLE_FIRST_ROW 14
#define COMMAND_WIDTH (TABLE_WIDTH - 79) // 77 columns before it, plus its two padding spaces
#define CPU_BAR_PADDING (TABLE_WIDTH - 63)
#define RAM_BAR_PADDING (TABLE_WIDTH - 79)
#define SUMMARY_PADDING (TABLE_WIDTH - 16)
// CP437 178 and 176, encoded as UTF-8 for the serial terminal.
#define BAR_FULL "\xe2\x96\x93"
#define BAR_EMPTY "\xe2\x96\x91"
#define RESET "\x1b[0m"
#define FRAME "\x1b[36m"
#define TITLE "\x1b[1;36m"
#define LABEL "\x1b[1m"
#define DIM "\x1b[2m"
#define GREEN "\x1b[32m"
#define BLUE "\x1b[94m"
#define YELLOW "\x1b[33m"
#define RED "\x1b[31m"
#define MAGENTA "\x1b[35m"

static const char *load_color(uint32_t percent, const char *normal)
{
    if (percent >= 85)
    {
        return RED;
    }

    if (percent >= 60)
    {
        return YELLOW;
    }

    return normal;
}

static const char *state_color(const struct thread_info *thread)
{
    if (thread->cancel_requested)
    {
        return YELLOW;
    }

    if (thread->state == THREAD_EXITING)
    {
        return MAGENTA;
    }

    if (thread->running)
    {
        return GREEN;
    }

    if (thread->state == THREAD_READY)
    {
        return FRAME;
    }

    if (thread->state == THREAD_SLEEPING)
    {
        return BLUE;
    }

    if (thread->state == THREAD_BLOCKED)
    {
        return YELLOW;
    }

    return RESET;
}

static unsigned previous_index(const struct task_table *table, uint32_t id, unsigned index)
{
    if (index < KERNEL_MAX_THREAD_INFO && table->shown_id[index] == id)
    {
        return index;
    }

    for (unsigned i = 0; i < KERNEL_MAX_THREAD_INFO; i++)
    {
        if (table->shown_id[i] == id)
        {
            return i;
        }
    }

    return KERNEL_MAX_THREAD_INFO;
}

static void command_name(uint32_t id, const char *name, char *command)
{
    if (!process_command_line(id, command, CONSOLE_LINE_SIZE + 1))
    {
        snprintf(command, CONSOLE_LINE_SIZE + 1, "%s", name);
    }
}

// Each frame is shown whole, while the caller holds the console lock for
// process_command_line() and process_print_begin() keeps it together.
static void render(struct task_table *table)
{
    static const char filled_glyphs[] = "▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓";
    static const char empty_glyphs[] = "░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░░";
    unsigned count = table->count;
    uint32_t now = table->load.ticks;
    uint32_t ticks = now - table->shown_at_tick;
    uint64_t elapsed_us = (uint64_t)ticks * KERNEL_TICK_MS * 1000;
    table->shown_at_tick = now;
    struct cpu_info *cpu = &table->cpu;
    unsigned percent = 0;
    unsigned filled;

    if (!table->cpu_known)
    {
        kernel_cpu_info(cpu);
        table->cpu_known = true;
    }

    uint64_t busy = 0;
    uint64_t core_busy[KERNEL_CORES];
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        uint64_t idle_now = table->load.idle_us[core];
        uint64_t idle = idle_now - table->shown_idle_us[core];
        table->shown_idle_us[core] = idle_now;
        if (idle > elapsed_us)
        {
            idle = elapsed_us;
        }

        core_busy[core] = elapsed_us - idle;
        busy += core_busy[core];
    }

    char scratch[128];
    uint32_t seconds = now / (1000 / KERNEL_TICK_MS);

    process_print(FRAME "╔═══════════╦══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╗" RESET "\n");
    snprintf(scratch, sizeof scratch, "%u / %u processes, %ux %s @ %lu MHz, serial: " DIM "%s", count, KERNEL_MAX_THREAD_INFO, cpu->cores, cpu->core, (unsigned long)(cpu->clock_hz / 1000000), cpu->serial);
    process_printf(FRAME "║ " RESET "%03lu:%02lu:%02lu" FRAME " ║ " RESET "%s%*s" RESET FRAME " ║" RESET "\n", (unsigned long)(seconds / 3600), (unsigned long)(seconds / 60 % 60), (unsigned long)(seconds % 60), scratch, SUMMARY_PADDING - (int)strlen(scratch) + 4, "");
    process_print(FRAME "╠═══════════╩══════════════════════════════════════════════════════════════════════════════════════════════════════════════════╣" RESET "\n");

    // Print CPU usage summary and per-core usage bars
    percent = elapsed_us ? (uint32_t)((busy * 100 + elapsed_us * KERNEL_CORES / 2) / (elapsed_us * KERNEL_CORES)) : 0;
    if (percent > 100)
    {
        percent = 100;
    }

    filled = percent * CPU_BAR_WIDTH / 100;
    const char *color = load_color(percent, GREEN);
    process_printf(FRAME "║ " RESET "CPU %s%.*s" DIM "%.*s " RESET "%s%3lu%%%*s" RESET FRAME " ║" RESET "\n", color, (int)filled * 3, filled_glyphs, (int)(CPU_BAR_WIDTH - filled) * 3, empty_glyphs, color, (unsigned long)percent, CPU_BAR_PADDING, "");

    // Print per-core CPU usage bars
    for (unsigned core = 0; core < KERNEL_CORES; core++)
    {
        percent = elapsed_us ? (uint32_t)(core_busy[core] * 100 / elapsed_us) : 0;
        filled = elapsed_us ? (uint32_t)(core_busy[core] * CPU_BAR_WIDTH / elapsed_us) : 0;
        if (filled > CPU_BAR_WIDTH)
        {
            filled = CPU_BAR_WIDTH;
        }

        const char *color = load_color(percent, GREEN);
        process_printf(FRAME "║ " RESET "C%-2u %s%.*s" DIM "%.*s " RESET "%s%3lu%%%*s" RESET FRAME " ║" RESET "\n", core, color, (int)filled * 3, filled_glyphs, (int)(CPU_BAR_WIDTH - filled) * 3, empty_glyphs, color, (unsigned long)percent, CPU_BAR_PADDING, "");
    }

    // Print RAM usage summary bar
    struct heap_info heap;
    kernel_heap_info(&heap);
    uint32_t fixed = cpu->static_ram_bytes + cpu->scratch_ram_bytes;
    uint32_t used = fixed + heap.arena_bytes;
    uint32_t heap_used = heap.used >= heap.stacks ? heap.used - heap.stacks : 0;
    percent = cpu->ram_bytes ? (uint32_t)(((uint64_t)used * 100 + cpu->ram_bytes / 2) / cpu->ram_bytes) : 0;
    filled = cpu->ram_bytes ? (uint32_t)((uint64_t)used * CPU_BAR_WIDTH / cpu->ram_bytes) : 0;
    if (filled > CPU_BAR_WIDTH)
    {
        filled = CPU_BAR_WIDTH;
    }

    process_printf(FRAME "║ " RESET "RAM " FRAME "%.*s" DIM "%.*s " RESET "%s%3lu%% " RESET "%6lu / %6lu%*s" FRAME " ║" RESET "\n", (int)filled * 3, filled_glyphs, (int)(CPU_BAR_WIDTH - filled) * 3, empty_glyphs, FRAME, (unsigned long)percent, (unsigned long)used, (unsigned long)cpu->ram_bytes, RAM_BAR_PADDING, "");
    process_print(FRAME "╠══════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════╣" RESET "\n");

    snprintf(scratch, sizeof scratch, "Kernel: Fixed %lu, Scratch %lu, Arenas %lu",
             (unsigned long)cpu->static_ram_bytes, (unsigned long)cpu->scratch_ram_bytes,
             (unsigned long)heap.arena_bytes);
    process_printf(FRAME "║ " RESET "%s%*s" FRAME " ║" RESET "\n", scratch, TABLE_WIDTH - 4 - (int)strlen(scratch), "");

    process_print(FRAME "╠════════╤══════════╤═══╤══════╤══════╤═════════════╤═════════════╤════════╤═══════════════════════════════════════════════════╣" RESET "\n");
    process_print(FRAME "║" RESET " PID    " FRAME "│" RESET " STATE    " FRAME "│" RESET " C " FRAME "│" RESET " CPU% " FRAME "│" RESET " WAIT " FRAME "│" RESET " CPU TIME    " FRAME "│" RESET " STACK       " FRAME "│" RESET " HEAP   " FRAME "│" RESET);
    process_printf(RESET " %-*s " FRAME "║" RESET "\n", COMMAND_WIDTH, "COMMAND");
    process_print(FRAME "╟────────┼──────────┼───┼──────┼──────┼─────────────┼─────────────┼────────┼───────────────────────────────────────────────────╢" RESET "\n");

    unsigned long stack_used = 0;
    unsigned long stack_size = 0;
    for (unsigned i = 0; i < count; i++)
    {
        unsigned previous = previous_index(table, table->info[i].id, i);
        uint64_t used = table->info[i].cpu_us;
        unsigned active_cores = 0;
        for (unsigned core = 0; core < KERNEL_CORES; core++)
        {
            uint64_t core_used = table->info[i].cpu_us_core[core];
            if (previous < KERNEL_MAX_THREAD_INFO)
            {
                uint64_t before = table->shown_cpu_us[previous][core];
                used -= before;
                core_used -= before;
            }

            if (core_used)
            {
                active_cores++;
            }
        }

        uint32_t percent = elapsed_us ? (uint32_t)(used * 100 / elapsed_us) : 0;
        if (percent > 100)
        {
            percent = 100;
        }

        uint32_t total = (uint32_t)(table->info[i].cpu_us / 1000);
        char wait[5] = "-";
        if (!table->info[i].idle)
        {
            uint64_t age = table->info[i].age_us;
            unsigned wait_percent = age ? (unsigned)((table->info[i].cpu_wait_us * 100 + age / 2) / age) : 0;
            if (wait_percent > 100)
            {
                wait_percent = 100;
            }

            snprintf(wait, sizeof wait, "%u%%", wait_percent);
        }

        char core[] = "-";
        if (table->info[i].core >= 0)
        {
            snprintf(core, sizeof core, "%c", 48 + table->info[i].core);
        }

        const char *state = thread_state_name(&table->info[i]);
        const char *color = state_color(&table->info[i]);
        command_name(table->info[i].id, table->info[i].name, scratch);
        size_t length = strlen(scratch);
        bool truncated = length > COMMAND_WIDTH;
        size_t shown = truncated ? COMMAND_WIDTH - 3 : length;
        size_t name_length = strcspn(scratch, " \t");
        if (name_length > shown)
        {
            name_length = shown;
        }

        int padding = COMMAND_WIDTH - (int)shown - (truncated ? 3 : 0);

        process_printf(FRAME "║" RESET " %6lu " FRAME "│" RESET " %s%-8s%s " FRAME "│" RESET " %s " FRAME "│" RESET " %s%3lu%%%s " FRAME "│" RESET " %4s " FRAME "│" RESET " %6lu.%03lus " FRAME "│" RESET " %5lu/%5lu " FRAME "│" RESET " %6lu " FRAME "│" RESET " %.*s" DIM "%.*s%s" RESET "%*s " FRAME "║" RESET "\n",
                       (unsigned long)table->info[i].id,
                       color,
                       state,
                       RESET,
                       core,
                       load_color(table->info[i].idle ? 100 - percent : percent, table->info[i].idle ? GREEN : RESET),
                       (unsigned long)percent,
                       RESET,
                       wait,
                       (unsigned long)(total / 1000),
                       (unsigned long)(total % 1000),
                       (unsigned long)table->info[i].stack_peak,
                       (unsigned long)table->info[i].stack_size,
                       (unsigned long)table->info[i].heap_bytes,
                       (int)name_length, scratch, (int)(shown - name_length), scratch + name_length,
                       truncated ? "..." : "", padding, "");

        stack_used += table->info[i].stack_peak;
        stack_size += table->info[i].stack_size;
    }

    process_print(FRAME "╠════════╧══════════╧═══╧══════╧══════╧═════════════╪═════════════╪════════╪═══════════════════════════════════════════════════╣\n" RESET);
    process_printf(FRAME "║                                                   " FRAME "│" RESET " %5lu/%5lu " FRAME "│" RESET " %6lu " FRAME "│                                                   ║\n" RESET, stack_used, stack_size, (unsigned long)heap_used);
    process_print(FRAME "╚═══════════════════════════════════════════════════╧═════════════╧════════╧═══════════════════════════════════════════════════╝" RESET);

    process_print("\n");
    table->drawn_count = count;
    table->drawn = true;

    for (unsigned i = 0; i < KERNEL_MAX_THREAD_INFO; i++)
    {
        table->shown_id[i] = i < count ? table->info[i].id : 0;
        for (unsigned core = 0; core < KERNEL_CORES; core++)
        {
            table->shown_cpu_us[i][core] = i < count ? table->info[i].cpu_us_core[core] : 0;
        }
    }
}

static int main(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
    {
        process_print(app_top.usage);
        return EXIT_FAILURE;
    }

    if (process_cancelled())
    {
        return EXIT_SUCCESS;
    }

    struct task_table *table = process_storage();
    if (!table)
    {
        table = kernel_malloc(sizeof *table);
        if (!table)
        {
            process_print("top: not enough process heap\n");
            return EXIT_FAILURE;
        }

        memset(table, 0, sizeof *table);
        process_set_storage(table);
    }

    table->count = kernel_thread_info(table->info, KERNEL_MAX_THREAD_INFO);
    kernel_load_info(&table->load);
    render(table);
    return EXIT_SUCCESS;
}

const struct process app_top = {
    .name = "top",
    .help = "one process snapshot; use watch -n 1000 top for live view",
    .usage = "usage: top\n",
    .stack_size = 1024,
    .entry = main,
};
